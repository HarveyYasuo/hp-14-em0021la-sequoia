//
//  Direct access to the 680M's register aperture, for the parts we drive ourselves.
//

#include "rmb.hpp"
#include <IOKit/IOService.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSData.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <sys/errno.h>
#include <sys/sysctl.h>

static volatile uint32_t *gMmio;
static IOMemoryMap *gMmioMap;
static IOPCIDevice *gThermalPci;
static constexpr uint64_t RegApertureSize = 0x80000;  // "Reg Aper: 512 KB"

static uint32_t dataU32(IORegistryEntry *e, const char *key) {
	auto d = OSDynamicCast(OSData, e->getProperty(key));
	return d && d->getLength() >= 4 ? *static_cast<const uint32_t *>(d->getBytesNoCopy()) : 0;
}

static bool mapMmio() {
	if (gMmio)
		return true;
	auto matching = IOService::serviceMatching("IOPCIDevice");
	if (!matching)
		return false;
	auto iter = IOService::getMatchingServices(matching);
	matching->release();
	if (!iter)
		return false;
	while (auto svc = OSDynamicCast(IOService, iter->getNextObject())) {
		if (dataU32(svc, "vendor-id") != 0x1002 || (dataU32(svc, "class-code") >> 16) != 0x03)
			continue;
		for (unsigned i = 0; i < svc->getDeviceMemoryCount(); i++) {
			auto mem = svc->getDeviceMemoryWithIndex(i);
			if (!mem || mem->getLength() != RegApertureSize)
				continue;
			gMmioMap = mem->map(rmbStage() == 1 ? kIOMapInhibitCache | kIOMapReadOnly : kIOMapInhibitCache);
			if (gMmioMap) {
				gMmio = reinterpret_cast<volatile uint32_t *>(gMmioMap->getVirtualAddress());
				if (gMmio && checkKernelArgument("-rmbthermalmmio")) {
					auto pci = static_cast<IOPCIDevice *>(svc);  // iterator matched IOPCIDevice
					if (pci->getDeviceMemoryWithRegister(kIOPCIConfigBaseAddress5) == mem) {
						pci->retain();
						gThermalPci = pci;
					}
				}
				LOG("mapped register aperture (device memory %u)", i);
			}
			break;
		}
		break;
	}
	iter->release();
	return gMmio != nullptr;
}

bool mmioAvailable() { return mapMmio(); }

bool publishSmuIfProbe(OSDictionary *result) {
	auto matching = IOService::serviceMatching("IOPCIDevice");
	if (!matching)
		return false;
	auto iter = IOService::getMatchingServices(matching);
	matching->release();
	if (!iter)
		return false;
	bool published = false;
	while (auto svc = OSDynamicCast(IOService, iter->getNextObject())) {
		if (dataU32(svc, "vendor-id") == 0x1002 && dataU32(svc, "device-id") == 0x1506 &&
		    (dataU32(svc, "class-code") >> 16) == 0x03) {
			published = svc->setProperty("RembrandtGfx-SMUInterfaceProbe", result);
			break;
		}
	}
	iter->release();
	return published;
}

uint32_t mmioRead(uint32_t reg) {
	return mapMmio() && reg < RegApertureSize / 4 ? gMmio[reg] : 0xFFFFFFFF;
}

namespace {
constexpr uint32_t TctlReg = 0x16600;  // THM instance 0, segment 0, offset 0
constexpr uint32_t TctlByteOffset = TctlReg * sizeof(uint32_t);
IOLock *gThermalLock;
bool gThermalRunning, gThermalInitialized, gThermalAwake = true, gThermalGpuOn = true;
bool gThermalRegistered;
unsigned gThermalInFlight, gThermalHooks;
uint64_t gThermalInterval, gThermalLifetime, gThermalFrame;
uint64_t gThermalNext, gThermalLastAt, gThermalReads;
uint64_t gThermalSmcCache;  // expiry in the upper bits, signed sp78 in the low 16
uint32_t gThermalLastRaw;
int32_t gThermalLastMilliC;
const char *gThermalStatus = "ready";
void (*gThermalRegister)(sysctl_oid *);
sysctl_handler_t gThermalHandleString;
sysctl_oid_list *gThermalDebugChildren;

void invalidateThermal(const char *status) {
	__atomic_store_n(&gThermalSmcCache, 0, __ATOMIC_RELEASE);
	gThermalStatus = status;
}

bool thermalOperational() {
	return gThermalInitialized && gThermalAwake && gThermalGpuOn && !gThermalInFlight &&
	       __atomic_load_n(&gThermalHooks, __ATOMIC_ACQUIRE) == ThermalRequiredHooks;
}

int thermalSysctl SYSCTL_HANDLER_ARGS {
	char value[224];
	auto lock = __atomic_load_n(&gThermalLock, __ATOMIC_ACQUIRE);
	if (!lock)
		return ENXIO;
	IOLockLock(lock);
	const auto now = mach_absolute_time();
	const auto cached = __atomic_load_n(&gThermalSmcCache, __ATOMIC_ACQUIRE);
	const unsigned hooks = __atomic_load_n(&gThermalHooks, __ATOMIC_ACQUIRE);
	const bool valid = cached && now < (cached & ~0xFFFFULL);
	const auto status = valid ? "ok" : cached ? "stale" : gThermalStatus;
	if (gThermalLastAt) {
		uint64_t age;
		absolutetime_to_nanoseconds(now - gThermalLastAt, &age);
		snprintf(value, sizeof(value),
		    "state=%s valid=%u last_Tctl_mC=%d last_raw=0x%08x age_ms=%llu reads=%llu hooks=0x%x smc=%s",
		    status, valid ? 1 : 0, gThermalLastMilliC, gThermalLastRaw, age / 1000000, gThermalReads, hooks, thermalSmcStatus());
	} else {
		snprintf(value, sizeof(value), "state=%s valid=0 reads=%llu hooks=0x%x smc=%s", status, gThermalReads, hooks, thermalSmcStatus());
	}
	IOLockUnlock(lock);

	const int error = gThermalHandleString(oidp, value, sizeof(value), req);
	if (error || !req->newptr)
		return error;
	if (!strcmp(value, "publish-smc"))
		return valid ? thermalPublishSmc() : EBUSY;

	IOLockLock(lock);
	int result = 0;
	if (!strcmp(value, "stop")) {
		__atomic_store_n(&gThermalRunning, false, __ATOMIC_RELEASE);
		invalidateThermal("stopped");
	} else if (strcmp(value, "start")) {
		result = EINVAL;
	} else if (!thermalOperational()) {
		result = EBUSY;
	} else if (!__atomic_load_n(&gThermalRunning, __ATOMIC_RELAXED)) {
		__atomic_store_n(&gThermalNext, mach_absolute_time(), __ATOMIC_RELAXED);
		invalidateThermal("waiting-otg0");
		__atomic_store_n(&gThermalRunning, true, __ATOMIC_RELEASE);
	}
	IOLockUnlock(lock);
	return result;
}

// Writes require root. Reads return the cache and never go to hardware.
sysctl_oid gThermalOid {
	nullptr, {nullptr}, OID_AUTO, static_cast<int>(CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_OID2),
	nullptr, 0, "rmb_tctl", thermalSysctl, "A", "Mendocino Tctl cache and monitor control", SYSCTL_OID_VERSION, 0
};

const char *thermalAccessFailure() {
	if (!thermalOperational())
		return "waiting-for-hardware";
	if (!rmbStage3Armed() || diskLogSleeping() || !gThermalPci || gThermalPci->isInactive())
		return "gpu-inactive";
	if (!gMmio || !gMmioMap || gMmioMap->getLength() != RegApertureSize ||
	    TctlByteOffset + sizeof(uint32_t) > gMmioMap->getLength())
		return "bar5-mapping";
	if (!thermalPciIdentity(gThermalPci))
		return "pci-identity";
	const auto bar = thermalPciRead(gThermalPci, kIOPCIConfigBaseAddress5);
	if ((bar & 7u) || !(bar & ~0xFu) || (bar & ~0xFu) != gMmioMap->getPhysicalAddress())
		return "bar5-mismatch";
	const auto command = thermalPciRead(gThermalPci, kIOPCIConfigCommand) & 0xFFFF;
	if (command == 0xFFFF || !(command & 2))
		return "pci-memory-disabled";
	UInt8 pm = 0;
	if (!gThermalPci->findPCICapability(kIOPCIPowerManagementCapability, &pm) ||
	    pm < 0x40 || pm > 0xF8 || (pm & 3))
		return "pci-pm-capability";
	const auto pmcsr = thermalPciRead(gThermalPci, pm + 4);
	if (pmcsr & 3)  // Includes an inaccessible config read (0xffff).
		return "pci-not-d0";
	return nullptr;
}
}  // namespace

void thermalResolve(KernelPatcher &patcher) {
	if (rmbStage() != 3 || !checkKernelArgument("-rmbthermalmmio"))
		return;
	auto resolve = [&patcher](const char *name) {
		auto address = patcher.solveSymbol(KernelPatcher::KernelID, name);
		patcher.clearError();
		return address;
	};
	gThermalRegister = reinterpret_cast<decltype(gThermalRegister)>(resolve("_sysctl_register_oid"));
	gThermalHandleString = reinterpret_cast<sysctl_handler_t>(resolve("_sysctl_handle_string"));
	gThermalDebugChildren = reinterpret_cast<sysctl_oid_list *>(resolve("_sysctl__debug_children"));
	if (auto lock = IOLockAlloc()) {
		nanoseconds_to_absolutetime(2000000000ULL, &gThermalInterval);
		nanoseconds_to_absolutetime(5000000000ULL, &gThermalLifetime);
		nanoseconds_to_absolutetime(16667000, &gThermalFrame);
		__atomic_store_n(&gThermalLock, lock, __ATOMIC_RELEASE);
	}
}

void thermalStart() {
	auto lock = __atomic_load_n(&gThermalLock, __ATOMIC_ACQUIRE);
	if (!lock || !gThermalPci || !thermalPciIdentity(gThermalPci) ||
	    !ipDiscIs(3, 13, 0, 8, TctlReg, ~0u))
		return;
	if (!thermalPowerNotifierReady() || !gThermalRegister || !gThermalHandleString || !gThermalDebugChildren)
		return;

	IOLockLock(lock);
	// A successful TTL preflight and init are required again after a reset or sleep.
	gThermalInitialized = true;
	gThermalGpuOn = true;
	invalidateThermal(gThermalAwake ? "ready" : "system-asleep");
	bool publish = !gThermalRegistered;
	gThermalRegistered = true;
	IOLockUnlock(lock);
	if (publish) {
		gThermalOid.oid_parent = gThermalDebugChildren;
		gThermalRegister(&gThermalOid);
		LOG("thermal: v89.1 cache available via debug.rmb_tctl");
	}
}

void thermalHooksReady(unsigned flags) {
	__atomic_fetch_or(&gThermalHooks, flags, __ATOMIC_RELEASE);
}

void thermalPowerTransition(bool awake) {
	if (auto lock = __atomic_load_n(&gThermalLock, __ATOMIC_ACQUIRE)) {
		IOLockLock(lock);
		gThermalAwake = awake;
		if (!awake)
			gThermalInitialized = false;
		invalidateThermal(awake ? "wake-awaiting-validation" : "system-asleep");
		IOLockUnlock(lock);
	}
}

void thermalBeginTransition(bool reset) {
	if (auto lock = __atomic_load_n(&gThermalLock, __ATOMIC_ACQUIRE)) {
		IOLockLock(lock);
		++gThermalInFlight;
		if (reset)
			gThermalInitialized = false;
		invalidateThermal(reset ? "reset-or-init" : "gpu-power-transition");
		IOLockUnlock(lock);
	}
}

void thermalEndTransition(ThermalTransition action) {
	if (auto lock = __atomic_load_n(&gThermalLock, __ATOMIC_ACQUIRE)) {
		IOLockLock(lock);
		if (action == ThermalTransition::Reset)
			gThermalInitialized = false;
		else if (action == ThermalTransition::PowerDown)
			gThermalGpuOn = false;
		else if (action == ThermalTransition::PowerUp)
			gThermalGpuOn = true;
		if (gThermalInFlight)
			--gThermalInFlight;
		IOLockUnlock(lock);
	}
}

bool thermalCachedSp78(uint16_t &encoded) {
	const auto cache = __atomic_load_n(&gThermalSmcCache, __ATOMIC_ACQUIRE);
	if (!cache || mach_absolute_time() >= (cache & ~0xFFFFULL))
		return false;
	encoded = static_cast<uint16_t>(cache);
	return true;
}

void thermalOnVblank(uint64_t rasterSampleTime) {
	if (!__atomic_load_n(&gThermalRunning, __ATOMIC_ACQUIRE) ||
	    mach_absolute_time() < __atomic_load_n(&gThermalNext, __ATOMIC_RELAXED))
		return;
	auto lock = __atomic_load_n(&gThermalLock, __ATOMIC_ACQUIRE);
	if (!IOLockTryLock(lock))
		return;
	const auto now = mach_absolute_time();
	if (__atomic_load_n(&gThermalRunning, __ATOMIC_RELAXED) &&
	    now >= __atomic_load_n(&gThermalNext, __ATOMIC_RELAXED) && now - rasterSampleTime < gThermalFrame) {
		__atomic_store_n(&gThermalNext, now + gThermalInterval, __ATOMIC_RELAXED);  // no catch-up
		if (!thermalOperational()) {
			IOLockUnlock(lock);
			return;
		}
		if (auto failure = thermalAccessFailure()) {
			invalidateThermal(failure);
		} else if (mach_absolute_time() - rasterSampleTime < gThermalFrame) {
			++gThermalReads;
			const auto raw = mmioRead(TctlReg);
			if (!raw || (raw >> 21) == 0x7FF) {
				invalidateThermal("invalid-register");
			} else {
				int32_t milliC = static_cast<int32_t>((raw >> 21) & 0x7ff) * 125;
				if ((raw & (1u << 19)) || ((raw >> 16) & 3) == 3)
					milliC -= 49000;
				// sp78 can represent -128 to just under +128 C. Never clamp bad data.
				if (milliC >= 128000 || milliC < -128000) {
					invalidateThermal("invalid-temperature");
				} else {
					gThermalLastAt = mach_absolute_time();
					gThermalLastRaw = raw;
					gThermalLastMilliC = milliC;
					const uint16_t encoded = static_cast<uint16_t>(milliC * 256 / 1000);
					const uint64_t expires = (gThermalLastAt + gThermalLifetime) & ~0xFFFFULL;
					__atomic_store_n(&gThermalSmcCache, expires | encoded, __ATOMIC_RELEASE);
				}
			}
		}
	}
	IOLockUnlock(lock);
}

// Stage 2: the three writes of one GetSmuVersion (0x02, "Get PMFW version") query on the PMFW
// mailbox, MP1 C2PMSG_90 / 82 / 66 = response cleared, argument 0, message. Linux sends the same
// query at init (smu_v13_0_check_fw_version, pm/swsmu/smu13/smu_v13_0.c:254-263). Nothing else.
static bool stage2MayWrite(uint32_t reg, uint32_t value) {
	constexpr uint32_t Msg = 0x16000 + 0x282, Arg = 0x16000 + 0x292, Resp = 0x16000 + 0x29a;
	uint32_t stage = rmbStage();  // stage 3 before its preflight passes is stage 2
	return (stage == 2 || stage == 3) && ((reg == Resp && !value) || (reg == Arg && !value) || (reg == Msg && value == 0x02));
}

// Stage 3, only once the preflight passed (rmbStage3Armed): GC and SDMA0 (GC segments 0 and 1:
// engines, golden settings, queue and fault registers), the PSP's C2PMSG_64 (destroy rings) and the
// PMFW mailbox (smu.cpp decides which messages). The bases are the ones the preflight checked against
// the discovery table. Nothing in the display engine (DCN, DMCUB, PHY, IH, display SMU mailbox
// 0x16283/93/9b) and not MM_INDEX.
static bool stage3MayWrite(uint32_t reg) {
	return rmbStage() == 3 && rmbStage3Armed() &&
	       ((reg >= 0x1260 && reg < 0x34C0) || (reg >= 0xA000 && reg < 0x10000) || reg == 0x16080 ||
	        reg == 0x16000 + 0x282 || reg == 0x16000 + 0x292 || reg == 0x16000 + 0x29a);
}

// Patch 0038 (-rmbgopflip): HUBP0 DCSURF_PRIMARY_SURFACE_ADDRESS / _HIGH (0x34C0 + 0x60a / 0x60b,
// dcn_3_1_6_offset.h), written by gopfb's 'amtr' flip. Nothing else of the DCN.
bool gGopFlipWrites;
static bool gopFlipMayWrite(uint32_t reg) {
	return gGopFlipWrites && rmbStage() == 3 && rmbStage3Armed() && (reg == 0x3aca || reg == 0x3acb || reg == 0x3aa6 || reg == 0x3aa7);  // + HUBP0 ADDR/TILING_CONFIG (0040)
}

void mmioWrite(uint32_t reg, uint32_t value) {
	if (rmbProbe() && !stage2MayWrite(reg, value) && !stage3MayWrite(reg) && !gopFlipMayWrite(reg)) {  // stages 1-3: only what the stage lists
		static uint32_t dropped;
		if (dropped++ < 40)
			LOG("mmio: stage %u dropped write %x = %x (#%u)", rmbStage(), reg, value, dropped);
		return;
	}
	if (mapMmio() && reg < RegApertureSize / 4)
		gMmio[reg] = value;
}

// CPU-visible VRAM (BAR0, 256 MB window onto the carve-out), mapped one page at a time.
static IODeviceMemory *gVram;
static IOMemoryMap *gVramPage;
static uint64_t gVramPageOff = ~0ULL;
// gVramPage is shared by every thread (DMUB ring code, dmub poll, vmwatch, submitscan): without this
// lock one thread released the page another was still reading through (ptscan page fault, 10-25).
// Also keeps MM_INDEX/MM_DATA pairs atomic.
static IOLock *gVramLock;

static IOLock *vramLock() {
	if (!gVramLock) {
		auto l = IOLockAlloc();
		if (l && !OSCompareAndSwapPtr(nullptr, l, &gVramLock))
			IOLockFree(l);
	}
	return gVramLock;
}

static bool findVram() {
	if (gVram)
		return true;
	auto matching = IOService::serviceMatching("IOPCIDevice");
	auto iter = matching ? IOService::getMatchingServices(matching) : nullptr;
	if (matching)
		matching->release();
	if (!iter)
		return false;
	while (auto svc = OSDynamicCast(IOService, iter->getNextObject())) {
		if (dataU32(svc, "vendor-id") != 0x1002 || (dataU32(svc, "class-code") >> 16) != 0x03)
			continue;
		for (unsigned i = 0; i < svc->getDeviceMemoryCount(); i++) {
			auto mem = svc->getDeviceMemoryWithIndex(i);
			if (mem && mem->getLength() >= 0x10000000) {
				gVram = mem;
				break;
			}
		}
		break;
	}
	iter->release();
	return gVram != nullptr;
}

// Indirect VRAM access through MM_INDEX (0x0) / MM_DATA (0x1) / MM_INDEX_HI (0x6), as Linux
// amdgpu_device_mm_access does, for offsets beyond the CPU-visible BAR window.
static uint32_t vramReadIndirect32(uint64_t off) {
	if (rmbProbe())
		return 0xFFFFFFFF;  // probe mode: this read needs MM_INDEX writes
	mmioWrite(0x0, static_cast<uint32_t>(off) | 0x80000000u);
	mmioWrite(0x6, static_cast<uint32_t>(off >> 31));
	return mmioRead(0x1);
}

// Kernel pointer to VRAM offset off (inside the BAR window), via a one-page mapping; null if unavailable.
static volatile uint8_t *vramPtr(uint64_t off) {
	uint64_t page = off & ~0xFFFULL;
	if (page != gVramPageOff) {
		if (gVramPage)
			gVramPage->release();
		gVramPage = gVram->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache, page, 0x1000);
		gVramPageOff = gVramPage ? page : ~0ULL;
		if (!gVramPage)
			return nullptr;
	}
	return reinterpret_cast<volatile uint8_t *>(gVramPage->getVirtualAddress() + (off & 0xFFF));
}

// Patch 0033 (-rmbhdpwatch): offsets past the BAR window read the carve-out at its physical address
// (FB_OFFSET << 24, 0x3c0000000 here), one uncached page at a time, without MM_INDEX (barred under the
// probe) and without the BAR/HDP. Read only. Linux on an APU reaches the whole carve-out this way.
bool gCarveRead;
static IOMemoryDescriptor *gCarveMd;
static IOMemoryMap *gCarvePage;
static uint64_t gCarvePageOff = ~0ULL;

// GC framebuffer location registers also used by the Mendocino PSP TMR hook.
bool readVramRange(uint64_t &base, uint64_t &size) {
	if (!mmioAvailable())
		return false;

	constexpr uint32_t GcBase = 0x1260;
	constexpr uint32_t FbLocationMask = 0xFFFFFF;
	uint32_t first = mmioRead(GcBase + 0x16fc);
	uint32_t last = mmioRead(GcBase + 0x16fd);
	if (first == UINT32_MAX || last == UINT32_MAX)
		return false;

	first &= FbLocationMask;
	last &= FbLocationMask;
	if (last < first || last == FbLocationMask)
		return false;

	base = static_cast<uint64_t>(first) << 24;
	size = (static_cast<uint64_t>(last) - first + 1) << 24;
	return true;
}

uint64_t carvePhysBase() {
	return (uint64_t)(mmioRead(0x1260 + 0x16e7) & 0xFFFFFF) << 24;
}

// Caller holds vramLock.
static bool carveRead64Locked(uint64_t off, uint64_t &v) {
	uint64_t mcBase, size;
	if (!readVramRange(mcBase, size) || off > size - sizeof(v) || (off & (sizeof(v) - 1)))
		return false;
	uint64_t base = carvePhysBase();
	if (!base || base == 0xFFFFFFull << 24)
		return false;
	uint64_t page = off & ~0xFFFULL;
	if (page != gCarvePageOff) {
		if (gCarvePage)
			gCarvePage->release();
		if (gCarveMd)
			gCarveMd->release();
		gCarvePage = nullptr;
		gCarvePageOff = ~0ULL;
		gCarveMd = IOMemoryDescriptor::withAddressRange(base + page, 0x1000, kIODirectionIn, nullptr);
		if (!gCarveMd)
			return false;
		gCarvePage = gCarveMd->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache, 0, 0x1000);
		if (!gCarvePage)
			return false;
		gCarvePageOff = page;
	}
	v = *reinterpret_cast<volatile uint64_t *>(gCarvePage->getVirtualAddress() + (off & 0xFFF));
	return true;
}

// Carve-out read by physical address at any offset (only with -rmbhdpwatch); ~0 if unavailable.
uint64_t carveRead64(uint64_t off) {
	auto l = gCarveRead ? vramLock() : nullptr;
	if (!l)
		return ~0ULL;
	IOLockLock(l);
	uint64_t v;
	if (!carveRead64Locked(off, v))
		v = ~0ULL;
	IOLockUnlock(l);
	return v;
}

uint64_t vramRead64(uint64_t off) {
	if (!findVram())
		return ~0ULL;
	auto l = vramLock();
	if (!l)
		return ~0ULL;
	IOLockLock(l);
	uint64_t v;
	if (off + 8 > gVram->getLength() && gCarveRead && rmbProbe()) {
		if (!carveRead64Locked(off, v))
			v = ~0ULL;
	} else if (off + 8 > gVram->getLength())
		v = vramReadIndirect32(off) | (uint64_t)vramReadIndirect32(off + 4) << 32;
	else {
		auto p = vramPtr(off);
		v = p ? *reinterpret_cast<volatile uint64_t *>(p) : ~0ULL;
	}
	IOLockUnlock(l);
	return v;
}

bool vramWrite32(uint64_t off, uint32_t value) {
	if (rmbProbe() || !findVram() || off + 4 > gVram->getLength())
		return false;
	auto l = vramLock();
	if (!l)
		return false;
	IOLockLock(l);
	auto p = vramPtr(off);
	if (p)
		*reinterpret_cast<volatile uint32_t *>(p) = value;
	IOLockUnlock(l);
	return p != nullptr;
}

// OSSSYS (IH) rings 0-2: {cntl, rptr, wptr} offsets from OSSSYS seg0 base 0x10A0 (osssys 5.0 layout).
// A VM run leaves IH ring 0 enabled with unacknowledged entries: the 680M then holds INTx asserted
// (PCI STATUS bit 3, even with no VM running) and keeps DMA-writing ring entries / the wptr
// writeback into the IOVAs the old guest set up, which the next guest's RAM reuses. In the guest
// INTx pin A shares IRQ 10 with the ICH9 SATA controller, so AppleAHCI's handler spins and the
// whole boot crawls (restart3: AHCI command timeouts, vCPU in AppleAHCI::PrimaryInterruptHandler).
// Disable and drain the rings like Linux navi10_ih_disable_interrupts (-rmbnoihq: don't).
void quiesceIh(const char *why) {
	if (rmbProbe() || checkKernelArgument("-rmbnoihq"))
		return;
	static constexpr uint32_t Base = 0x10A0;
	static constexpr struct { uint32_t cntl, rptr, wptr; } rings[] {{0x80, 0x83, 0x84}, {0x8c, 0x8f, 0x90}, {0x98, 0x9b, 0x9c}};
	for (size_t i = 0; i < arrsize(rings); i++) {
		auto &r = rings[i];
		uint32_t cntl = mmioRead(Base + r.cntl), rptr = mmioRead(Base + r.rptr), wptr = mmioRead(Base + r.wptr);
		if (cntl == 0xFFFFFFFF) {
			LOG("ihq: %s: register aperture not readable", why);
			return;
		}
		if (i == 0)
			cntl &= ~(1U << 17);  // ENABLE_INTR (ring 0 only)
		mmioWrite(Base + r.cntl, cntl & ~1U);  // RB_ENABLE
		mmioWrite(Base + r.rptr, 0);
		mmioWrite(Base + r.wptr, 0);
		LOG("ihq: %s: ring %zu cntl %08x rptr %x wptr %x -> cntl %08x rptr %x wptr %x", why, i, cntl, rptr, wptr,
		    mmioRead(Base + r.cntl), mmioRead(Base + r.rptr), mmioRead(Base + r.wptr));
	}
}

// Shutdown stop, after the watchdog has stopped sampling. Runtime recovery leaves the
// ring and its producer/consumer positions intact.
void ihStopNow(const char *why) {
	static constexpr uint32_t Base = 0x10A0;
	static constexpr uint32_t cntls[] {0x80, 0x8c, 0x98};
	if (!mapMmio())
		return;
	for (size_t i = 0; i < arrsize(cntls); i++) {
		uint32_t before = gMmio[Base + cntls[i]];
		gMmio[Base + cntls[i]] = before & ~((i == 0 ? 1U << 17 : 0U) | 1U);  // ENABLE_INTR (ring 0), RB_ENABLE
		LOG("irq: STOP (%s): ring %zu cntl %08x -> %08x", why, i, before, gMmio[Base + cntls[i]]);
	}
}

static IONotifier *gPciNotifier;
static IOPCIDevice *gGpuPci;
static IOPCIAddressSpace gGpuSpace;
// At publish macOS has not enabled memory decode yet: turn it on for the quiesce, then restore
// COMMAND. If INTx is still pending afterwards, set Interrupt Disable (Apple's driver uses MSI).
// Virtual calls only (no IOPCIFamily symbol imports); the nub was identified by its properties.
static struct { IOPCIDevice *pci; IOPCIAddressSpace sp; const char *name; } gIrqDevs[8];
static int gIrqDevCount;

static bool pciPublished(void *, void *, IOService *svc, IONotifier *) {
	uint32_t cls = dataU32(svc, "class-code");
	if ((cls == 0x010802 || cls == 0x0c0330) && gIrqDevCount < static_cast<int>(arrsize(gIrqDevs))) {
		auto &d = gIrqDevs[gIrqDevCount++];
		d.pci = static_cast<IOPCIDevice *>(svc);
		d.sp.bits = dataU32(svc, "reg") & 0x00FFFF00;
		d.name = cls == 0x010802 ? "nvme" : "xhci";
	}
	if (dataU32(svc, "vendor-id") != 0x1002 || (cls >> 16) != 0x03)
		return true;
	if (rmbProbe()) {
		// Probe mode: COMMAND and the IH rings stay as the firmware left them. ipdisc.cpp reads, and
		// writes only MM_INDEX / MM_INDEX_HI through its own mapping (saved and restored).
		ipDiscProbe(svc);
		return true;
	}
	auto pci = static_cast<IOPCIDevice *>(svc);
	IOPCIAddressSpace sp;
	sp.bits = dataU32(svc, "reg") & 0x00FFFF00;  // phys.hi: bus/device/function, config space
	gGpuPci = pci, gGpuSpace = sp;
	uint16_t cmd = pci->configRead16(sp, static_cast<UInt8>(kIOPCIConfigCommand)), st = pci->configRead16(sp, static_cast<UInt8>(kIOPCIConfigStatus));
	pci->configWrite16(sp, static_cast<UInt8>(kIOPCIConfigCommand), cmd | kIOPCICommandMemorySpace);
	quiesceIh("at PCI publish");
	uint16_t st2 = pci->configRead16(sp, static_cast<UInt8>(kIOPCIConfigStatus));
	uint16_t newCmd = cmd;
	if ((st2 & 0x8) && !checkKernelArgument("-rmbkeepintx"))
		newCmd |= kIOPCICommandInterruptDisable;
	pci->configWrite16(sp, static_cast<UInt8>(kIOPCIConfigCommand), newCmd);
	LOG("ihq: PCI command %04x status %04x -> after quiesce status %04x, command %04x (status now %04x)", cmd, st, st2,
	    pci->configRead16(sp, static_cast<UInt8>(kIOPCIConfigCommand)), pci->configRead16(sp, static_cast<UInt8>(kIOPCIConfigStatus)));
	return true;
}

// GPU interrupt delivery as the device sees it: COMMAND/STATUS (INTx disable, INTx pending) and
// the MSI capability (enable, address, data). "-" when the nub was never published.
int gpuIrqState(char *buf, int n) {
	if (!gGpuPci)
		return snprintf(buf, n, "-");
	auto r8 = [](uint8_t o) { return gGpuPci->configRead8(gGpuSpace, o); };
	auto r16 = [](uint8_t o) { return gGpuPci->configRead16(gGpuSpace, o); };
	auto r32 = [](uint8_t o) { return gGpuPci->configRead32(gGpuSpace, o); };
	int k = snprintf(buf, n, "cmd %04x st %04x", r16(kIOPCIConfigCommand), r16(kIOPCIConfigStatus));
	for (uint8_t c = r8(0x34) & 0xFC, i = 0; c && i < 48; c = r8(c + 1) & 0xFC, i++) {
		if (r8(c) == 0x05) {
			uint16_t ctl = r16(c + 2);
			bool b64 = ctl & 0x80;
			k += snprintf(buf + k, n - k, " msi ctl %04x addr %x_%08x data %04x", ctl, b64 ? r32(c + 8) : 0, r32(c + 4),
			              r16(b64 ? c + 12 : c + 8));
		} else if (r8(c) == 0x11) {
			k += snprintf(buf + k, n - k, " msix ctl %04x", r16(c + 2));
		}
	}
	return k;
}

// Where NVMe / xHCI send their interrupts: "<name> bb:dd.f st <status> msi d<dest APIC> v<vector>" or
// "msix <ctl> [i:d<dest> v<vector>(m = masked)]" for the first 4 table entries (table read through an
// uncached map of its BAR). Matched against the CPU 0 LAPIC IRR/ISR at the stall.
int pciIrqTargets(char *buf, int n) {
	int k = 0;
	for (int i = 0; i < gIrqDevCount && k < n; i++) {
		auto pci = gIrqDevs[i].pci;
		auto sp = gIrqDevs[i].sp;
		auto r8 = [&](uint8_t o) { return pci->configRead8(sp, o); };
		auto r16 = [&](uint8_t o) { return pci->configRead16(sp, o); };
		auto r32 = [&](uint8_t o) { return pci->configRead32(sp, o); };
		k += snprintf(buf + k, n - k, "%s%s %02x:%02x.%x st %04x", k ? "; " : "", gIrqDevs[i].name, (sp.bits >> 16) & 0xFF,
		              (sp.bits >> 11) & 0x1F, (sp.bits >> 8) & 7, r16(kIOPCIConfigStatus));
		for (uint8_t c = r8(0x34) & 0xFC, j = 0; c && j < 48 && k < n; c = r8(c + 1) & 0xFC, j++) {
			if (r8(c) == 0x05) {
				uint16_t ctl = r16(c + 2);
				uint32_t addr = r32(c + 4);
				uint16_t data = r16(ctl & 0x80 ? c + 12 : c + 8);
				k += snprintf(buf + k, n - k, " msi %04x d%x v%x", ctl, (addr >> 12) & 0xFF, data & 0xFF);
			} else if (r8(c) == 0x11) {
				uint16_t ctl = r16(c + 2);
				uint32_t tbl = r32(c + 4), bir = tbl & 7;
				k += snprintf(buf + k, n - k, " msix %04x", ctl);
				if (!(ctl & 0x8000) || bir > 5)
					continue;
				uint8_t barReg = static_cast<uint8_t>(0x10 + 4 * bir);
				uint32_t lo = r32(barReg);
				uint64_t pa = lo & ~0xFULL;
				if ((lo & 6) == 4)
					pa |= static_cast<uint64_t>(r32(barReg + 4)) << 32;
				pa += tbl & ~7U;
				uint32_t entries = (ctl & 0x7FF) + 1;
				entries = entries < 4 ? entries : 4;
				auto md = IODeviceMemory::withRange(pa, entries * 16);
				auto map = md ? md->map(kIOMapInhibitCache) : nullptr;
				if (map) {
					auto t = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
					for (uint32_t e = 0; e < entries && k < n; e++)
						k += snprintf(buf + k, n - k, " [%u:d%x v%x%s]", e, (t[e * 4] >> 12) & 0xFF, t[e * 4 + 2] & 0xFF,
						              t[e * 4 + 3] & 1 ? "m" : "");
					map->release();
				}
				if (md)
					md->release();
			}
		}
	}
	return k;
}


void ihQuiesceAtBoot() {
	auto matching = IOService::serviceMatching("IOPCIDevice");
	if (!matching)
		return;
	gPciNotifier = IOService::addMatchingNotification(gIOFirstPublishNotification, matching, pciPublished, nullptr);
	matching->release();
	LOG("ihq: PCI publish notifier %s", gPciNotifier ? "armed" : "MISSING");
}
