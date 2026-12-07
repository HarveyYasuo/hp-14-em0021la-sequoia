//
//  GC firmware substitution. HWLibs embeds Navi 23's signed GC microcode and hands it to the PSP,
//  which rejects it on Rembrandt (status 0x8000030a). Point HWLibs' firmware descriptors at the
//  APU's images instead (fw.s: the set built in, Rembrandt's yellow_carp_* or Mendocino's
//  gc_10_3_7_* / psp_13_0_8_toc / sdma_5_2_7 / dcn_3_1_6_dmcub). Descriptor layout (0x38 bytes):
//  +0x0C u32 size, +0x20 data pointer.
//

#include "rmb.hpp"
#include "fw.hpp"
#include <IOKit/IOService.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>

#if defined(RMB_EXPERIMENTAL_VCN_FIRMWARE)
bool vcnBackendPrepare(KernelPatcher &, size_t, mach_vm_address_t, size_t);
bool vcnBackendStartRequested();
void vcnBackendStartRoute(KernelPatcher &, size_t, mach_vm_address_t, size_t);
#endif

namespace {

struct Substitution {
	const char *symbol;
	const uint8_t *data;
	uint32_t size;
};

#if defined(RMB_EXPERIMENTAL_VCN_FIRMWARE)
// Firmware-only experiment on 24H241 HWLibs (SHA 0e461a85...). Supply bytes
// before native PSP initialization and inspect the load result without
// requesting a queue start. Never change the native PSP or engine result.
constexpr uint32_t VcnPayloadBytes = 574800;
constexpr uint32_t VcnFirmwareVersion = 0x04121022;
constexpr uint32_t VcnCgsFirmwareId = 0x14; // native first VCN instance
struct VcnTtlFwInfo {
	void *data;
	uint32_t capacity;
	uint32_t copied;
};
struct VcnPspStatus {
	uint32_t loaded;
	uint32_t hasAddress;
	uint64_t address;
};
static_assert(sizeof(VcnTtlFwInfo) == 16, "native TtlFwInfo ABI");
static_assert(sizeof(VcnPspStatus) == 16, "native IPI PSP status ABI");
mach_vm_address_t orgGetFirmware;
mach_vm_address_t orgIpiPspHwInit;
using VcnPspQuery = uint32_t (*)(uint64_t, uint32_t, VcnPspStatus *);
VcnPspQuery gVcnPspQuery;
bool gVcnPspProbeReady;
bool gVcnPayloadSupplied;

uint64_t wrapGetFirmware(uint64_t self, uint64_t nameArg, uint64_t infoArg,
                         uint64_t d, uint64_t e, uint64_t f) {
	auto original = reinterpret_cast<Fn6>(orgGetFirmware);
	auto result = original(self, nameArg, infoArg, d, e, f);
	if ((result & 0xFF) || !__atomic_load_n(&gVcnPspProbeReady, __ATOMIC_ACQUIRE) ||
	    !self || !nameArg || !infoArg)
		return result; // never replace an available native image
	if (strcmp(reinterpret_cast<const char *>(nameArg), "ativvaxy_vcn3_1.dat"))
		return result;
	auto info = reinterpret_cast<VcnTtlFwInfo *>(infoArg);
	if (!info->data || info->capacity < VcnPayloadBytes) {
		LOG("vcnfw: native destination unavailable or too small (capacity %u)", info->capacity);
		return result;
	}
	memcpy(info->data, fw_apu_vcn, VcnPayloadBytes);
	info->copied = VcnPayloadBytes;
	__atomic_store_n(&gVcnPayloadSupplied, true, __ATOMIC_RELEASE);
	LOG("vcnfw: supplied %u Yellow Carp bytes (version %#x)", VcnPayloadBytes, VcnFirmwareVersion);
	return 1; // The native read contract reports success for bytes copied.
}

bool hasVcnPspEntry(uint64_t context) {
	// _ipi_psp_hw_init consumes this native IPI list. Inspect the same entry
	// type and byte count before attributing a status to the supplied payload.
	auto ipi = *reinterpret_cast<const uint8_t *const *>(context);
	if (!ipi)
		return false;
	auto count = *reinterpret_cast<const uint32_t *>(ipi + 0x7b0);
	if (count > 0x2d)
		return false;
	for (uint32_t i = 0; i < count; ++i) {
		auto entry = reinterpret_cast<const uint32_t *>(ipi + 0xa8 + i * 0x28);
		if (entry[0] == VcnCgsFirmwareId && entry[4] == VcnPayloadBytes)
			return true;
	}
	return false;
}

uint64_t wrapIpiPspHwInit(uint64_t context, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto result = reinterpret_cast<Fn6>(orgIpiPspHwInit)(context, b, c, d, e, f);
	if (!context || !__atomic_load_n(&gVcnPayloadSupplied, __ATOMIC_ACQUIRE))
		return result;

	if (!(result & 0xFF) || !hasVcnPspEntry(context)) {
		LOG("vcnfw: PSP status not queried: native IPI initialization failed or no matching entry");
		return result;
	}

	// Same IPI query that backs CGS +0xd0, but no _engine_initialize, queue
	// operation or engine flags. It may wait for the native PSP completion.
	VcnPspStatus status {};
	auto queryResult = gVcnPspQuery(context, VcnCgsFirmwareId, &status);
	if (queryResult == 0)
		LOG("vcnfw: native PSP query id=%#x loaded=%u hasAddress=%u",
		    VcnCgsFirmwareId, status.loaded, status.hasAddress);
	else
		LOG("vcnfw: native PSP query id=%#x failed (status=%u)", VcnCgsFirmwareId, queryResult);
	return result;
}

void routeVcnPspProbe(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	constexpr const char *ReadFirmware = "__ZN14AmdTtlServices11getFirmwareEPKcP10_TtlFwInfo";
	constexpr const char *PspInit = "_ipi_psp_hw_init";
	auto reader = patcher.solveSymbol(index, ReadFirmware, address, size);
	patcher.clearError();
	auto init = patcher.solveSymbol(index, PspInit, address, size);
	patcher.clearError();
	auto query = patcher.solveSymbol(index, "_ipi_psp_query_fw_loading_status", address, size);
	patcher.clearError();

	// Check the instructions backing the reader ABI, IPI list layout and PSP
	// status callback before using offsets from the archived HWLibs.
	constexpr uint8_t readerArgs[] {0x48, 0x89, 0xd3, 0x49, 0x89, 0xf6};
	constexpr uint8_t listCount[] {0x4c, 0x8b, 0x23, 0x41, 0x8b, 0x8c, 0x24, 0xb0, 0x07, 0, 0};
	constexpr uint8_t listType[] {0x47, 0x8b, 0xbc, 0x2c, 0xa8, 0, 0, 0};
	constexpr uint8_t listSize[] {0x43, 0x8b, 0x84, 0x2c, 0xb8, 0, 0, 0};
	constexpr uint8_t statusCall[] {0x49, 0x8b, 0x7e, 0x40, 0x48, 0x8d, 0x55, 0xd8, 0x89, 0xc6, 0x41, 0xff, 0x56, 0x50};
	auto matches = [address, size](mach_vm_address_t fn, size_t offset, const uint8_t *bytes, size_t length) {
		return fn && fn >= address && fn - address < size && offset <= size - (fn - address) &&
		       length <= size - (fn - address) - offset &&
		       !memcmp(reinterpret_cast<const void *>(fn + offset), bytes, length);
	};
	uint32_t version = 0;
	if (FW_SIZE(vcn) == VcnPayloadBytes)
		memcpy(&version, fw_apu_vcn + 0x60, sizeof(version));
	if (version != VcnFirmwareVersion || memcmp(fw_apu_vcn + 0xa0, "AMD@", 4) ||
	    !matches(reader, 0xe, readerArgs, sizeof(readerArgs)) ||
	    !matches(init, 0x161, listCount, sizeof(listCount)) ||
	    !matches(init, 0x1a6, listType, sizeof(listType)) ||
	    !matches(init, 0x235, listSize, sizeof(listSize)) ||
	    !matches(query, 0x9f, statusCall, sizeof(statusCall))) {
		LOG("vcnfw: PSP probe withheld (missing or mismatched HWLibs ABI or payload)");
		return;
	}

	gVcnPspQuery = reinterpret_cast<VcnPspQuery>(query);
	// Publish readiness only after both hooks succeed. If only the first
	// route succeeds, it remains a passthrough and no bytes are supplied.
	KernelPatcher::RouteRequest statusRoute {PspInit, wrapIpiPspHwInit, orgIpiPspHwInit};
	if (!patcher.routeMultiple(index, &statusRoute, 1, address, size)) {
		patcher.clearError();
		LOG("vcnfw: native PSP observation hook not installed; no supply");
		return;
	}
	KernelPatcher::RouteRequest readRoute {ReadFirmware, wrapGetFirmware, orgGetFirmware};
	bool ready = patcher.routeMultiple(index, &readRoute, 1, address, size);
	patcher.clearError();
	__atomic_store_n(&gVcnPspProbeReady, ready, __ATOMIC_RELEASE);
	LOG("vcnfw: firmware-only PSP probe %s", ready ? "ready" : "not installed");
}
#endif

// psp_tmr_init sends the TOC (psp+0x3588 data, psp+0x3580 size) with LOAD_TOC; the PSP answers
// with the TMR size it needs. Rembrandt's PSP rejects Navi 23's TOC, so give it yellow_carp_toc.
mach_vm_address_t orgPspTmrInit;
mach_vm_address_t gPspTmrUnload;
mach_vm_address_t gPspRingStop;
uint64_t gPsp;
IONotifier *gPowerNotifier;

// A VM restart (or guest S3 resume) can't re-init a PSP that still has the old run's TAs, TMR and
// rings: every KM command then times out. Apple never tears these down at shutdown, and
// psp_hw_exit's TMR destroy fails while TAs are still loaded (pexit1: psp_tmr_destroy failed; the
// next VM boot froze the host). Use Apple's own S3 sequence (psp_power_down_event's full branch,
// same order as Linux psp_suspend): unload the TAs, then the TMR, then stop the UM and KM rings
// (-rmbnopspexit: don't).
const char *const pspTeardown[] {"_psp_hdcp_unload", "_psp_hc_unload", "_psp_ras_unload", "_psp_dtm_unload",
	"_psp_asd_unload", "_psp_tmr_unload"};
mach_vm_address_t gPspTeardown[arrsize(pspTeardown)];
void pspTeardownSeq(uint64_t p, const char *tag) {
	for (size_t i = 0; i < arrsize(pspTeardown); i++) {
		if (!gPspTeardown[i])
			continue;
		auto r = reinterpret_cast<uint64_t (*)(uint64_t)>(gPspTeardown[i])(p);
		LOG("%s: %s = %llx, C2PMSG_64 %08x", tag, pspTeardown[i] + 1, r & 0xFFFFFFFF, mmioRead(0x16080));
	}
	for (uint64_t ring = 1; ring <= 2; ring++) {
		auto r = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t)>(gPspRingStop)(p, ring);
		LOG("%s: psp_ring_stop(%llu) = %llx, C2PMSG_64 %08x", tag, ring, r & 0xFFFFFFFF, mmioRead(0x16080));
	}
}
IOReturn powerHandler(void *, void *, UInt32 type, IOService *, void *arg, vm_size_t) {
	if (sleepEntering(type, arg) || type == kIOMessageSystemWillPowerOff || type == kIOMessageSystemWillRestart)
		thermalPowerTransition(false);
	else if (type == kIOMessageSystemHasPoweredOn)
		thermalPowerTransition(true);
	// Stage 3: headless and no sleep support. Only the shutdown / restart steps below run, without
	// the panel power-off; sleep and wake messages are ignored (disable sleep for the test).
	if (type == kIOMessageSystemWillPowerOff || type == kIOMessageSystemWillRestart || type == kIOMessageSystemWillSleep)
		smuWatchStop();  // patch 0036: no SMU queries from the watch thread past this point
	bool s3 = rmbStage() == 3;
	if (s3 && type != kIOMessageSystemWillPowerOff && type != kIOMessageSystemWillRestart) {
		static bool logged;
		if (sleepEntering(type, arg) && !logged)
			logged = true, LOG("stage 3: system sleep is not supported, nothing done for it");
		return kIOReturnSuccess;
	}
	if (type == kIOMessageSystemWillPowerOff || type == kIOMessageSystemWillRestart) {
		LOG("shutdown: %s received", type == kIOMessageSystemWillPowerOff ? "WillPowerOff" : "WillRestart");
		irqStopForShutdown("shutdown");  // patch 0026: before haltGfxEngines / MODE2
		if (!s3) {
			edpAllowPowerOff("shutdown");
			edpPowerOffNow("shutdown");
		}
	}
	else if (sleepEntering(type, arg)) {
		if (type != kIOMessageSystemWillSleep)
			LOG("sleep: from dark wake (capability change drops CPU)");
		vramCrcStep("sleep");
		diskLogSleep(true);
		gKiqSleepSkip = true;
		edpAllowPowerOff("sleep");
		gWakeWatchArmed = true;
		gWakePost = true;
		gEdpLinkPause = true;
	}
	else if (type == kIOMessageSystemHasPoweredOn) {
		diskLogSleep(false);
		gKiqSleepSkip = false;
		edpAllowPowerOff(nullptr);  // aborted or finished sleep: wake training OFFs must stay NULLed
		panelWakeWatch();
		gEdpLinkPause = false;
		gEdpLinkKick = true;
		vramCrcStep("full wake");
	}
	else if (cpuCapChange(type, arg, true)) {
		// Resumed into dark wake: the sleep-entry panic clock must stop here (10-27 false panic
		// 38 s after a WillSleep with two dark wakes and no HasPoweredOn in between).
		LOG("wake: dark wake (capability change brings CPU back)");
		vramCrcStep("dark wake");
		diskLogSleep(false);
	}
	// Power off: skip the PSP teardown + SMU MODE2. They only existed so the next VM start in the same
	// host boot could re-init the PSP (dropped); on bare metal PSP/SMU are platform-wide and a MODE2
	// right before ACPI S5 is the suspect for the 10-31 Shut Down hang. Restart keeps them
	// (-rmbpspexitoff = old behaviour at power off too).
	if (type == kIOMessageSystemWillPowerOff && gPsp && !checkKernelArgument("-rmbpspexitoff")) {
		LOG("psp-exit: power off, PSP teardown + MODE2 skipped (bare metal)");
		gPsp = 0;
	}
	if ((type == kIOMessageSystemWillPowerOff || type == kIOMessageSystemWillRestart) && gPsp && gPspRingStop) {
		auto p = gPsp;
		gPsp = 0;
		LOG("psp-exit: %s, C2PMSG_64 %08x", type == kIOMessageSystemWillPowerOff ? "power off" : "restart",
		    mmioRead(0x16080));
		if (!checkKernelArgument("-rmbnohalt"))
			haltGfxEngines("at shutdown");
		pspTeardownSeq(p, "psp-exit");
		smuExitReset("psp-exit");
		quiesceIh("at shutdown");
	}
	if (type == kIOMessageSystemWillPowerOff || type == kIOMessageSystemWillRestart)
		LOG("shutdown: RembrandtGfx shutdown steps done");
	return kIOReturnSuccess;
}
bool skipFwType(uint32_t type);

uint64_t wrapPspTmrInit(uint64_t psp, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto p = reinterpret_cast<uint8_t *>(psp);
	uint32_t fwCount = *reinterpret_cast<uint32_t *>(p + 0x34a0);
	uint32_t autoIdx = *reinterpret_cast<uint32_t *>(p + 0x3590);
	LOG("fw: TOC %#x bytes -> %#x; fwCount %u autoIdx %#x; RLC_CNTL %x RLC_STAT %x BOOTLOAD %x GRBM %x",
	    *reinterpret_cast<uint32_t *>(p + 0x3580), FW_SIZE(toc), fwCount, autoIdx,
	    mmioRead(0xA000 + 0x4c00), mmioRead(0xA000 + 0x4c04), mmioRead(0xA000 + 0x4e8d), mmioRead(0x1260 + 0x0da4));
	// _psp_np_fw_load sends GFX_CMD_ID_AUTOLOAD_RLC (0x21) only when i == psp+0x3590 AND the entry
	// was not skipped by wrapCapCheck. If autoIdx is unset (0xffffffff) or points to a skipped type,
	// point it at the last non-skipped firmware entry so AUTOLOAD_RLC is guaranteed to run.
	if (fwCount > 0 && fwCount <= 45) {
		bool needFix = autoIdx >= fwCount;
		if (!needFix) {
			uint32_t t = *reinterpret_cast<uint32_t *>(p + 0x2c0c + autoIdx * 0x28);
			needFix = skipFwType(t);
		}
		if (needFix) {
			uint32_t last = 0xFFFFFFFFu;
			for (uint32_t i = fwCount; i-- > 0;) {
				uint32_t t = *reinterpret_cast<uint32_t *>(p + 0x2c0c + i * 0x28);
				if (!skipFwType(t)) {
					last = i;
					break;
				}
			}
			if (last != 0xFFFFFFFFu) {
				*reinterpret_cast<uint32_t *>(p + 0x3590) = last;
				LOG("fw: fixed autoIdx %#x -> %u (type %u)", autoIdx, last,
				    *reinterpret_cast<uint32_t *>(p + 0x2c0c + last * 0x28));
			}
		}
	}
	*reinterpret_cast<const uint8_t **>(p + 0x3588) = fw_apu_toc;
	*reinterpret_cast<uint32_t *>(p + 0x3580) = FW_SIZE(toc);
	auto r = reinterpret_cast<Fn6>(orgPspTmrInit)(psp, b, c, d, e, f);
	LOG("fw: psp_tmr_init = %llx, TMR size %#llx", r & 0xFFFFFFFF, *reinterpret_cast<uint64_t *>(p + 0xaf8));
	// A previous VM run (or a guest S3 resume) leaves the PSP's TMR set up, so LOAD_TOC fails.
	// Linux destroys the TMR on suspend; do it here and retry (-rmbnotmrfix: don't).
	if ((r & 0xFFFFFFFF) && gPspTmrUnload && !checkKernelArgument("-rmbnotmrfix")) {
		auto u = reinterpret_cast<uint64_t (*)(uint64_t)>(gPspTmrUnload)(psp);
		r = reinterpret_cast<Fn6>(orgPspTmrInit)(psp, b, c, d, e, f);
		LOG("fw: stale TMR: psp_tmr_unload = %llx, retry psp_tmr_init = %llx, TMR size %#llx", u & 0xFFFFFFFF,
		    r & 0xFFFFFFFF, *reinterpret_cast<uint64_t *>(p + 0xaf8));
	}
	if (!(r & 0xFFFFFFFF) && !checkKernelArgument("-rmbnopspexit")) {
		gPsp = psp;
		if (!gPowerNotifier)
			gPowerNotifier = registerPrioritySleepWakeInterest(powerHandler, nullptr, nullptr);
		LOG("psp-exit: armed (notifier %s)", gPowerNotifier ? "ok" : "MISSING");
	}
	return r;
}

// psp_power_down_event(psp, flags*): with psp+0x28 bit 5 clear (dGPU BACO style, our case) a real
// power-down (*flags & 1) only saves np fw state and keeps the TAs, TMR and rings, assuming the
// PSP keeps its state. The guest's S3 wake re-inits the PSP from scratch (power_up_event calls
// psp_hardware_initialization), but the old TMR still holds DMUB, so its LOAD_IP_FW fails with
// 0x80000029/0x80000007 (s3wake4). Do the full branch's teardown too (-rmbnos3psp: don't).
mach_vm_address_t orgPspPowerDown;
uint64_t wrapPspPowerDown(uint64_t psp, uint64_t flags, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	bool light = !(*reinterpret_cast<uint64_t *>(psp + 0x28) & 0x20) && (*reinterpret_cast<uint8_t *>(flags) & 1);
	gartCensus("sleep entry");
	auto r = reinterpret_cast<Fn6>(orgPspPowerDown)(psp, flags, c, d, e, f);
	LOG("psp-sleep: power_down_event (%s branch), C2PMSG_64 %08x", light ? "light" : "full/none", mmioRead(0x16080));
	edpPanelPowerLost();
	if (light && gPspRingStop && !checkKernelArgument("-rmbnos3psp")) {
		pspTeardownSeq(psp, "psp-sleep");
		// Save before MODE2: it resets the GCVM context regs, so a later save sees no table (s3wake13).
		gartCensus("after psp-sleep");
		gartSave();
		// Guest S3 keeps the APU powered: the MEC that hung on Apple's sleep-entry UNMAP_QUEUES
		// (s3wake11: KIQ rptr 86/a0, MEC2 IP 4a1) is still hung on wake and never fetches the KIQ
		// ring again. Reset GFX like at shutdown (-rmbnos3mode2: don't).
		if (!checkKernelArgument("-rmbnos3mode2")) {
			haltGfxEngines("at sleep");
			smuExitReset("psp-sleep");
		}
	} else {
		gartCensus("after psp-sleep");
		gartSave();
	}
	vramCrcStep("psp-sleep");
	return r;
}

// psp_np_fw_load walks HWLibs' firmware list and asks this which types to load (HWLibs' own type
// numbering; the PSP failure event tag is this type). Skip Navi 23-only images Rembrandt lacks.
bool skipFwType(uint32_t type) {
	switch (type) {
		case 22:  // RLCP (Navi 23 RLC v2.4 only; Mendocino gc_10_3_7_rlc.bin is v2.2 with no RLCP)
		case 9:   // CP MES (Navi 23 only; Mendocino GC 10.3.7 has no MES)
		case 10:  // MES STACK (Navi 23 only; Mendocino GC 10.3.7 has no MES)
			return gcHwVersion() == 0xa0307 && !checkKernelArgument("-rmbkeepn23fw");
		case 30:  // global tap delays (Navi 23 RLC v2.4 only)
		case 31:  // SE0 tap delays
		case 32:  // SE1 tap delays
			return true;
		case 35:  // DMUB. Stage 3 is headless: the DMCUB the firmware started drives the panel, so it
			return rmbStage() == 3;  // is neither stopped (dmubResetForLoad below) nor reloaded
		default:
			return false;
	}
}

mach_vm_address_t orgCapCheck;
uint64_t wrapCapCheck(uint64_t psp, uint64_t type, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = skipFwType(type & 0xFFFFFFFF) ? 0 : reinterpret_cast<Fn6>(orgCapCheck)(psp, type, c, d, e, f) & 0xFF;
	if (r && (type & 0xFFFFFFFF) == 35)  // DMUB
		dmubResetForLoad();
	if (rmbVerbose() || rmbStage() == 3)
		LOG("fw: np_fw_load type %llu -> %s", type & 0xFFFFFFFF, r ? "load" : "skip");
	return r;
}

// Patch 0022. SETUP_TMR as Linux sends it for PSP 13.0.8.
// HWLibs' _psp_tmr_load fills only the GPU address and the size, and _psp_cmd_km_buf_prep copies
// just those three dwords into the command buffer (cmd 5: +0x1c, +0x20, +0x24), which
// _psp_cmd_km_allocate_buf has zeroed. So tmr_flags and system_phy_addr reach the TOS as 0.
// Linux v6.12 psp_prep_tmr_cmd_buf (amdgpu_psp.c:762-784) sets, for every ASIC and so for MP0
// 13.0.8 (boot_time_tmr = false, :213-224): bitfield.virt_phy_addr = 1 and system_phy_addr =
// amdgpu_gmc_vram_pa = mc - vram_start + (GCMC_VM_FB_OFFSET << 24). On a UMA chip the TMR lives in
// system RAM, and the physical address is the only one that needs no GPU-side translation.
// Applied only on the 610M, only when the TMR lies inside the FB range the chip reports and the
// three fields are still 0. -rmbtmrvirtonly: send Apple's command untouched.
// Command buffer layout (Linux psp_gfx_if.h, struct psp_gfx_cmd_resp): dword 2 = cmd_id, 7/8 =
// buf_phy_addr lo/hi, 9 = buf_size, 10 = tmr_flags (bit 1 = virt_phy_addr), 11/12 = system_phy_addr.
mach_vm_address_t orgPspCmdKmBufPrep;
uint64_t wrapPspCmdKmBufPrep(uint64_t psp, uint64_t inBuf, uint64_t handle, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgPspCmdKmBufPrep)(psp, inBuf, handle, d, e, f);
	if ((r & 0xFFFFFFFF) || !psp || !inBuf || !handle || *reinterpret_cast<const uint32_t *>(inBuf) != 5)
		return r;
	uint32_t slot = *reinterpret_cast<const uint32_t *>(handle);
	if (slot > 0xf || !mmioAvailable())
		return r;
	auto buf = *reinterpret_cast<uint32_t **>(psp + 0x760 + slot * 0x38ull);
	if (!buf || buf[2] != 5)
		return r;
	constexpr uint32_t G0 = 0x1260;
	uint64_t mc = (static_cast<uint64_t>(buf[8]) << 32) | buf[7];
	uint64_t tmrSize = buf[9];
	uint64_t fbBase = static_cast<uint64_t>(mmioRead(G0 + 0x16fc) & 0xFFFFFF) << 24;
	uint64_t fbTop = (static_cast<uint64_t>(mmioRead(G0 + 0x16fd) & 0xFFFFFF) << 24) | 0xFFFFFF;
	uint64_t fbOff = static_cast<uint64_t>(mmioRead(G0 + 0x16e7) & 0xFFFFFF) << 24;
	bool inFb = tmrSize && fbTop > fbBase && mc >= fbBase && mc + tmrSize - 1 <= fbTop;
	bool untouched = !buf[10] && !buf[11] && !buf[12];
	uint64_t pa = mc - fbBase + fbOff;
	// The header asks for a 4 KB aligned address. This hook also runs for _psp_cmd_km_submit_rt
	// (the retry path), which prepares the same command again.
	bool apply = gcHwVersion() == 0xa0307 && inFb && fbOff && untouched && !(pa & 0xfff) &&
	             !checkKernelArgument("-rmbtmrvirtonly");
	LOG("psp-km: SETUP_TMR as HWLibs built it: mc %x_%08x size %#x flags %x sys_pa %x_%08x; mc %% size %#llx; FB %x_%08x-%x_%08x offset %x_%08x",
	    buf[8], buf[7], buf[9], buf[10], buf[12], buf[11], tmrSize ? mc % tmrSize : 0,
	    static_cast<uint32_t>(fbBase >> 32), static_cast<uint32_t>(fbBase), static_cast<uint32_t>(fbTop >> 32),
	    static_cast<uint32_t>(fbTop), static_cast<uint32_t>(fbOff >> 32), static_cast<uint32_t>(fbOff));
	if (apply) {
		buf[10] = 2;  // bitfield.virt_phy_addr (bit 1; bit 0 is sriov_enabled)
		buf[11] = static_cast<uint32_t>(pa);
		buf[12] = static_cast<uint32_t>(pa >> 32);
		LOG("psp-km: SETUP_TMR 610M: sent as Linux does: virt_phy_addr=1 sys_pa %x_%08x", buf[12], buf[11]);
	} else {
		LOG("psp-km: SETUP_TMR left as HWLibs built it (610M %d, inside FB %d, FB offset set %d, fields zero %d, -rmbtmrvirtonly %d)",
		    gcHwVersion() == 0xa0307, inFb, fbOff != 0, untouched, checkKernelArgument("-rmbtmrvirtonly"));
	}
	return r;
}

mach_vm_address_t orgPspCmdKmSubmit;
uint64_t wrapPspCmdKmSubmit(uint64_t psp, uint64_t inBuf, uint64_t outResp, uint64_t d, uint64_t e, uint64_t f) {
	uint32_t cmd = inBuf ? *reinterpret_cast<const uint32_t *>(inBuf) : 0;
	uint32_t fwType = (inBuf && cmd == 6) ? *reinterpret_cast<const uint32_t *>(inBuf + 0x10) : 0;
	// Where each firmware sits (GPU address) and its size: fields +4, +8, +0xc of the request.
	uint32_t fwLo = (inBuf && cmd == 6) ? *reinterpret_cast<const uint32_t *>(inBuf + 0x4) : 0;
	uint32_t fwHi = (inBuf && cmd == 6) ? *reinterpret_cast<const uint32_t *>(inBuf + 0x8) : 0;
	uint32_t fwSize = (inBuf && cmd == 6) ? *reinterpret_cast<const uint32_t *>(inBuf + 0xc) : 0;
	auto r = reinterpret_cast<Fn6>(orgPspCmdKmSubmit)(psp, inBuf, outResp, d, e, f);
	// The submit's return is 0 even when the TOS refuses the command; the TOS answer is the first
	// dword of the response (status, then session id at +4: _psp_asd_load reads the id from there).
	// With a non-zero 4th argument the submit returns without waiting and leaves the response
	// untouched: there is nothing to read then (tos shows ffffffff).
	uint32_t tos = (outResp && !d) ? *reinterpret_cast<const uint32_t *>(outResp) : 0xFFFFFFFF;
	if (rmbStage() == 3 || rmbVerbose() || (r & 0xFFFFFFFF)) {
		if (cmd == 0xd) {
			LOG("psp-km: AUTOLOAD_RLC (0xd) ret=%llx tos=%x; RLC_CNTL=%x RLC_STAT=%x BOOTLOAD=%x CP_STAT=%x GRBM=%x",
			    r & 0xFFFFFFFF, tos, mmioRead(0xA000 + 0x4c00), mmioRead(0xA000 + 0x4c04), mmioRead(0xA000 + 0x4e8d),
			    mmioRead(0x1260 + 0x0f40), mmioRead(0x1260 + 0x0da4));
		} else if (cmd == 6) {
			LOG("psp-km: LOAD_IP_FW type=%u ret=%llx tos=%x; CP_STAT=%x GRBM=%x; fw mc %x_%08x size %#x", fwType,
			    r & 0xFFFFFFFF, tos, mmioRead(0x1260 + 0x0f40), mmioRead(0x1260 + 0x0da4), fwHi, fwLo, fwSize);
		} else {
			LOG("psp-km: cmd=%#x ret=%llx tos=%x; CP_STAT=%x GRBM=%x", cmd, r & 0xFFFFFFFF, tos,
			    mmioRead(0x1260 + 0x0f40), mmioRead(0x1260 + 0x0da4));
		}
	}
	return r;
}

// DMCUB: dmcub_set_fw_entry_info sends DCN 3.1.x to dmcub_dcn31_get_fw_constrant, which only
// records the version; HWLibs has no DCN 3.1 image, so the DMUB firmware is never handed to the
// PSP and DAL's DMUB never comes up. Queue Rembrandt's signed image the way the DCN 3.0.2 path
// queues atidmcub_0.dat: dmcub_load_fw(dmcub, name, data, size, fw entry list).
mach_vm_address_t orgDcn31FwConstraint, gDmcubLoadFw;
uint64_t wrapDcn31FwConstraint(uint64_t ver, uint64_t dmcub, uint64_t list, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgDcn31FwConstraint)(ver, dmcub, list, d, e, f);
	uint64_t ok = 0;
	if (gDmcubLoadFw)
		ok = reinterpret_cast<Fn6>(gDmcubLoadFw)(dmcub, reinterpret_cast<uint64_t>("atidmcub_0.dat"),
			reinterpret_cast<uint64_t>(fw_apu_dmcub), FW_SIZE(dmcub), list, 0) & 0xFF;
	LOG("fw: DCN %llx: queued the embedded DMCUB (%#x bytes) -> %llu", ver & 0xFFFFFFFF, FW_SIZE(dmcub), ok);
	return r;
}

bool gFwHooksOk;     // the PSP hooks of this stage are in place
size_t gFwSubsDone;  // GC descriptors pointed at the embedded images (11 = all)
bool gSdmaSubDone;   // SDMA descriptor pointed at the embedded image

}  // namespace

bool thermalPowerNotifierReady() { return gPowerNotifier != nullptr; }

// Stage 3 preflight: is the embedded firmware the set for this chip, and did every hook and
// descriptor substitution of firmwareRoute succeed?
bool firmwareReady(const char *set) {
	size_t n = strlen(set);
	bool right = !strncmp(fw_apu_manifest, "set=", 4) && !strncmp(fw_apu_manifest + 4, set, n) && fw_apu_manifest[4 + n] == ' ';
	if (!right || !gFwHooksOk || gFwSubsDone != 11 || !gSdmaSubDone || !FW_SIZE(toc) || !FW_SIZE(sdma))
		LOG("fw: not ready: want set %s, hooks %d, descriptors %zu of 11, sdma %d (%#x B), TOC %#x bytes; embedded: %.60s", set,
		    gFwHooksOk, gFwSubsDone, gSdmaSubDone, FW_SIZE(sdma), FW_SIZE(toc), fw_apu_manifest);
	return right && gFwHooksOk && gFwSubsDone == 11 && gSdmaSubDone && FW_SIZE(toc) && FW_SIZE(sdma);
}

void firmwareRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	LOG("fw: embedded %s", fw_apu_manifest);
#if defined(RMB_EXPERIMENTAL_VCN_FIRMWARE)
	bool prepRequested = checkKernelArgument("-rmbvcnprepare");
	bool backendRequested = checkKernelArgument("-rmbvcnbackend");
	bool legacyFirmwareRequested = checkKernelArgument("-rmbvcnfirmware");
	bool videoExposed = checkKernelArgument("-rmbvcn");
	bool vcnIdentity = rmbStage() == 3 && !videoExposed &&
	                   ipDiscIs(11, 10, 3, 7, 0x1260, 0xA000) &&
	                   ipDiscIs(12, 3, 1, 1, 0x7800, 0x7E00);
	if (vcnIdentity && (prepRequested || (backendRequested && legacyFirmwareRequested &&
	                                      !checkKernelArgument("-rmbvcnpsptest"))))
		vcnBackendPrepare(patcher, index, address, size);
	if (legacyFirmwareRequested)
		LOG("vcnfw: legacy firmware argument does not authorize supply");
#else
	if (checkKernelArgument("-rmbvcnpsptest") || checkKernelArgument("-rmbvcnfirmware"))
		LOG("vcnfw: disabled at build time (VCN_FIRMWARE=1 required); native firmware path unchanged");
#endif
	const Substitution subs[] {
		{"_gc_10_3_4_me_ucode", fw_apu_me, FW_SIZE(me)},
		{"_gc_10_3_4_pfp_ucode", fw_apu_pfp, FW_SIZE(pfp)},
		{"_gc_10_3_4_ce_ucode", fw_apu_ce, FW_SIZE(ce)},
		{"_gc_10_3_4_mec_ucode", fw_apu_mec, FW_SIZE(mec)},
		{"_gc_10_3_4_mec_jt_ucode", fw_apu_mec_jt, FW_SIZE(mec_jt)},
		{"_gc_10_3_4_rlc_ucode", fw_apu_rlc, FW_SIZE(rlc)},
		{"_gc_10_3_4_rlc_srlist_cntl", fw_apu_srlist_cntl, FW_SIZE(srlist_cntl)},
		{"_gc_10_3_4_rlc_srlist_gpm_mem", fw_apu_srlist_gpm, FW_SIZE(srlist_gpm)},
		{"_gc_10_3_4_rlc_srlist_srm_mem", fw_apu_srlist_srm, FW_SIZE(srlist_srm)},
		{"_gc_10_3_4_rlc_lx6_iram_ucode", fw_apu_rlc_iram, FW_SIZE(rlc_iram)},
		{"_gc_10_3_4_rlc_lx6_dram_ucode", fw_apu_rlc_dram, FW_SIZE(rlc_dram)},
	};
	KernelPatcher::RouteRequest reqs[] {
		{"_psp_tmr_init", wrapPspTmrInit, orgPspTmrInit},
		{"_psp_np_fw_load_capability_check", wrapCapCheck, orgCapCheck},
		{"_psp_cmd_km_submit", wrapPspCmdKmSubmit, orgPspCmdKmSubmit},
		{"_dmcub_dcn31_get_fw_constrant", wrapDcn31FwConstraint, orgDcn31FwConstraint},
		{"_psp_power_down_event", wrapPspPowerDown, orgPspPowerDown},
	};
	gDmcubLoadFw = patcher.solveSymbol(index, "_dmcub_load_fw", address, size);
	patcher.clearError();
	gPspTmrUnload = patcher.solveSymbol(index, "_psp_tmr_unload", address, size);
	patcher.clearError();
	gPspRingStop = patcher.solveSymbol(index, "_psp_ring_stop", address, size);
	patcher.clearError();
	for (size_t i = 0; i < arrsize(pspTeardown); i++) {
		gPspTeardown[i] = patcher.solveSymbol(index, pspTeardown[i], address, size);
		patcher.clearError();
		if (!gPspTeardown[i])
			LOG("fw: %s not found", pspTeardown[i]);
	}
	// Stage 3 takes the first three only: no DMUB image is queued (headless) and Apple's
	// psp_power_down_event stays as it is (no sleep support at this stage).
	size_t nreqs = rmbStage() == 3 ? 3 : arrsize(reqs);
	gFwHooksOk = patcher.routeMultiple(index, reqs, nreqs, address, size);
	if (!gFwHooksOk)
		LOG("fw: failed to route PSP firmware hooks (err %d)", patcher.getError());
	patcher.clearError();
	// Patch 0022: routed on its own, so a failure here leaves the three hooks above in place.
	if (rmbStage() == 3) {
		KernelPatcher::RouteRequest tmrReq[] {
			{"_psp_cmd_km_buf_prep", wrapPspCmdKmBufPrep, orgPspCmdKmBufPrep},
		};
		bool tmrOk = patcher.routeMultiple(index, tmrReq, 1, address, size);
		LOG("fw: SETUP_TMR hook (_psp_cmd_km_buf_prep) %s; tmr %s", tmrOk ? "installed" : "NOT installed",
		    checkKernelArgument("-rmbtmrvirtonly") ? "virtual only (-rmbtmrvirtonly)" : "virtual + physical, as Linux");
		patcher.clearError();
	}

	for (auto &s : subs) {
		auto desc = patcher.solveSymbol<uint8_t *>(index, s.symbol, address, size);
		patcher.clearError();
		if (!desc) {
			LOG("fw: %s not found", s.symbol);
			continue;
		}
		auto oldSize = *reinterpret_cast<uint32_t *>(desc + 0x0C);
		*reinterpret_cast<uint32_t *>(desc + 0x0C) = s.size;
		*reinterpret_cast<const uint8_t **>(desc + 0x20) = s.data;
		gFwSubsDone++;
		LOG("fw: %s %#x -> %#x bytes", s.symbol + 11, oldSize, s.size);
	}
	if (auto sdmaDesc = patcher.solveSymbol<uint8_t *>(index, "_sdma_5_2_3_ucode", address, size)) {
		auto oldSize = *reinterpret_cast<uint32_t *>(sdmaDesc + 0x08);
		*reinterpret_cast<const char **>(sdmaDesc + 0x00) = "9";
		*reinterpret_cast<uint32_t *>(sdmaDesc + 0x08) = FW_SIZE(sdma);
		*reinterpret_cast<const uint8_t **>(sdmaDesc + 0x10) = fw_apu_sdma;
		gSdmaSubDone = true;
		LOG("fw: sdma_5_2_3_ucode %#x -> %#x bytes", oldSize, FW_SIZE(sdma));
	} else {
		LOG("fw: _sdma_5_2_3_ucode not found");
	}
	patcher.clearError();
#if defined(RMB_EXPERIMENTAL_VCN_FIRMWARE)
	if (checkKernelArgument("-rmbvcnpsptest")) {
		bool startRequested = backendRequested && vcnBackendStartRequested();
		if (vcnIdentity && !prepRequested && !legacyFirmwareRequested &&
		    (!backendRequested || startRequested) && firmwareReady("mendocino")) {
			routeVcnPspProbe(patcher, index, address, size);
			if (startRequested && __atomic_load_n(&gVcnPspProbeReady, __ATOMIC_ACQUIRE))
				vcnBackendStartRoute(patcher, index, address, size);
		} else {
			LOG("vcnfw: PSP probe withheld (incompatible device, firmware setup or VCN arguments)");
		}
	}
#endif
}
