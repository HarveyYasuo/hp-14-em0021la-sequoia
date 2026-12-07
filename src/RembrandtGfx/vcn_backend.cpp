// Experimental adaptations for the native VCN 3.1.1 start sequence.
#include "rmb.hpp"
#include "vcn_mmhub_map.hpp"
#include <IOKit/IOReturn.h>

bool vcnBackendPrepare(KernelPatcher &, size_t, mach_vm_address_t, size_t);

namespace {
bool sharedBufferReady;
mach_vm_address_t orgFillVmmRegisters;
mach_vm_address_t orgVcnHwInit;
bool mmhubHookInstalled;
mach_vm_address_t orgStaticInitialize;
mach_vm_address_t orgSecureDpgInitialize;
bool accelRouteSeen;
size_t accelRouteIndex;
mach_vm_address_t accelRouteAddress;
size_t accelRouteSize;
size_t startRouteIndex;
mach_vm_address_t startRouteAddress;
size_t startRouteSize;
bool startRouteSeen;
bool startHooksInstalled;
bool contextRefsInstalled;
mach_vm_address_t orgSharedStop;
mach_vm_address_t orgContextStop;
void (*releaseCapability)(uint8_t *);

constexpr uint32_t PhysicalMmhubBase = 0x1A000;
constexpr uint32_t LegacySharedBytes = 0x58;
constexpr uint32_t ExtendedSharedBytes = 0x5C;
constexpr uint32_t SmuInfoFlag = 1U << 11;
constexpr size_t SharedSizeStoreOffset = 0x37A;
constexpr size_t SharedAllocSizeOffset = 0x3A8;
constexpr size_t VmmMmhubRegisters = 0xEF8;
constexpr size_t SharedVcnHead = 0x148;
constexpr size_t SharedVcnNext = 0x10;
constexpr unsigned SharedVcnChannel = 9;
constexpr size_t MaxVcnQueueRefs = 32;
struct VcnQueueRef {
	uint8_t *context;
	void *engine;
	uint32_t channel;
};
// Serialized by Apple's context and close guards. Each entry records the exact
// engine and channel that startQueue incremented.
VcnQueueRef queueRefs[MaxVcnQueueRefs];
static_assert(arrsize(VcnMmhubMap) == 214, "native MMHUB table shape");

bool isMendocinoVcn() {
	return rmbStage() == 3 && ipDiscIs(11, 10, 3, 7, 0x1260, 0xA000) &&
	       ipDiscIs(12, 3, 1, 1, 0x7800, 0x7E00);
}

bool isMendocinoMmhub() {
	return isMendocinoVcn() && ipDiscIs(34, 2, 4, 0, 0x13200, PhysicalMmhubBase);
}

uint8_t *findSite(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size,
                  const char *symbol, size_t offset, const uint8_t *bytes, size_t length) {
	auto fn = patcher.solveSymbol(index, symbol, address, size);
	patcher.clearError();
	if (!fn || fn < address || fn - address >= size || offset > size - (fn - address) ||
	    length > size - (fn - address) - offset)
		return nullptr;
	auto site = reinterpret_cast<uint8_t *>(fn + offset);
	return memcmp(site, bytes, length) ? nullptr : site;
}

bool matchesAt(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size,
               const char *symbol, size_t offset, const uint8_t *bytes, size_t length) {
	return findSite(patcher, index, address, size, symbol, offset, bytes, length);
}

template <typename Fn>
Fn vcnMethod(const void *object, size_t slot) {
	return reinterpret_cast<Fn>((*reinterpret_cast<const mach_vm_address_t *const *>(object))[slot / sizeof(mach_vm_address_t)]);
}

bool trackQueueRef(void *engine, uint8_t *context) {
	for (auto &ref : queueRefs) {
		if (!ref.context) {
			ref = {context, engine, SharedVcnChannel};
			return true;
		}
	}
	return false;
}

bool takeQueueRef(uint8_t *context, void *&engine, uint32_t &channel) {
	for (auto &ref : queueRefs) {
		if (ref.context != context)
			continue;
		engine = ref.engine;
		channel = ref.channel;
		ref = {};
		return true;
	}
	return false;
}

IOReturn startSharedQueue(void *engine, uint8_t *context, IOReturn status) {
	// The caller still holds Apple's power assertion and accelerator lock.
	if (!vcnMethod<bool (*)(void *, unsigned)>(engine, 0x258)(engine, SharedVcnChannel))
		return kIOReturnUnsupported;
	if (!trackQueueRef(engine, context)) {
		// Bounded table exhausted: undo this acquisition instead of leaking it.
		vcnMethod<void (*)(void *, unsigned)>(engine, 0x260)(engine, SharedVcnChannel);
		return kIOReturnNoResources;
	}
	return status;
}

void stopSharedQueue(uint8_t *context) {
	void *engine = nullptr;
	uint32_t channel = 0;
	if (!takeQueueRef(context, engine, channel))
		return;
	if (engine)
		vcnMethod<void (*)(void *, unsigned)>(engine, 0x260)(engine, channel);
}

void removeSharedContext(uint8_t *context) {
	stopSharedQueue(context);
	// Capability was acquired before linking, independently of startQueue.
	releaseCapability(context);
}

void wrapSharedStop(uint8_t *client) {
	if (__atomic_load_n(&contextRefsInstalled, __ATOMIC_ACQUIRE)) {
		auto shared = *reinterpret_cast<uint8_t **>(client + 0x100);
		auto context = shared ? *reinterpret_cast<uint8_t **>(shared + SharedVcnHead) : nullptr;
		// Normal close enters sharedStop under the accelerator's power and
		// exclusion guards. The native free still owns capability and objects.
		for (; context; context = *reinterpret_cast<uint8_t **>(context + SharedVcnNext))
			stopSharedQueue(context);
	}
	reinterpret_cast<void (*)(uint8_t *)>(orgSharedStop)(client);
}

void wrapContextStop(uint8_t *context) {
	// Exceptional teardown (for example AMDAccelShared::free) stops each
	// context without sharedStop. The native call site keeps Apple's guards.
	if (__atomic_load_n(&contextRefsInstalled, __ATOMIC_ACQUIRE))
		stopSharedQueue(context);
	reinterpret_cast<void (*)(uint8_t *)>(orgContextStop)(context);
}

void writeContextCall(uint8_t *site, size_t size, const uint8_t *args, size_t argSize,
                      mach_vm_address_t target, bool returnsStatus) {
	// movabs target,%rax; call *%rax. Keep all replacement instructions inside
	// the verified window, including the original status destination (%r15d).
	constexpr uint8_t call[] {0xff, 0xd0};
	constexpr uint8_t status[] {0x41, 0x89, 0xc7};
	memset(site, 0x90, size);
	memcpy(site, args, argSize);
	auto p = site + argSize;
	*p++ = 0x48;
	*p++ = 0xb8;
	memcpy(p, &target, sizeof(target));
	p += sizeof(target);
	memcpy(p, call, sizeof(call));
	if (returnsStatus)
		memcpy(p + sizeof(call), status, sizeof(status));
}

void stageContextCall(uint8_t *expected, size_t size, const uint8_t *args, size_t argSize,
                      mach_vm_address_t target, bool returnsStatus) {
	memset(expected, 0x90, size);
	writeContextCall(expected, size, args, argSize, target, returnsStatus);
}

bool installContextRefs(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	// Only replace the two calls while their owners still hold Apple's guards.
	// Validate the native layout/semantics used by the close hook as well.
	constexpr uint8_t create[] {0x49, 0x8b, 0x06, 0x4c, 0x89, 0xf7, 0xbe, 9, 0, 0, 0, 0xff, 0x90, 0x58, 2, 0, 0,
	                            0x84, 0xc0, 0x41, 0xbf, 0xc7, 2, 0, 0xe0, 0x45, 0x0f, 0x45, 0xfc};
	constexpr uint8_t remove[] {0x48, 0x8b, 0x08, 0x48, 0x89, 0xc7, 0xbe, 9, 0, 0, 0, 0xff, 0x91, 0x60, 2, 0, 0,
	                            0x4c, 0x89, 0xff, 0xe8, 0x3d, 0x67, 2, 0};
	constexpr uint8_t close[] {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x10,
	                           0x48, 0x89, 0xfb, 0x48, 0x8b, 0x87, 0xf8, 0, 0, 0, 0x48, 0x8b, 0x8f, 0, 1, 0, 0};
	constexpr uint8_t initFlag[] {0xc6, 0x83, 0x90, 0, 0, 0, 0};
	constexpr uint8_t stopFlag[] {0x80, 0xbb, 0x90, 0, 0, 0, 1};
	constexpr uint8_t createArgs[] {0x4c, 0x89, 0xf7, 0x4c, 0x89, 0xee, 0x44, 0x89, 0xe2}; // r14, r13, r12d
	constexpr uint8_t removeArgs[] {0x4c, 0x89, 0xff}; // r15
	constexpr size_t AbsoluteCallBytes = 12;
	static_assert(sizeof(createArgs) + AbsoluteCallBytes + 3 <= sizeof(create));
	static_assert(sizeof(removeArgs) + AbsoluteCallBytes <= sizeof(remove));
	auto createSite = findSite(patcher, index, address, size,
		"__ZN29AMDRadeonX6000_AMDAccelShared16CreateVcnContextEP23sVideoContextCreateInfoP23sVideoContextReturnInfo",
		0x185, create, sizeof(create));
	auto removeSite = findSite(patcher, index, address, size,
		"__ZN29AMDRadeonX6000_AMDAccelShared16RemoveVcnContextEj", 0xd8, remove, sizeof(remove));
	constexpr const char *SharedStop = "__ZN39AMDRadeonX6000_AMDAccelSharedUserClient10sharedStopEv";
	if (!createSite || !removeSite ||
	    !matchesAt(patcher, index, address, size, SharedStop, 0, close, sizeof(close)) ||
	    !matchesAt(patcher, index, address, size,
		"__ZN33AMDRadeonX6000_AMDAccelVCNContext4initEP37AMDRadeonX6000_AMDGraphicsAcceleratorP35AMDRadeonX6000_AMDAccelVideoContextP23sVideoContextCreateInfo",
		0x12c, initFlag, sizeof(initFlag)) ||
	    !matchesAt(patcher, index, address, size, "__ZN33AMDRadeonX6000_AMDAccelVCNContext4stopEv",
		0x12, stopFlag, sizeof(stopFlag)))
		return false;

	releaseCapability = reinterpret_cast<decltype(releaseCapability)>(patcher.solveSymbol(index,
		"__ZN33AMDRadeonX6000_AMDAccelVCNContext17releaseCapabilityEv", address, size));
	patcher.clearError();
	if (!releaseCapability)
		return false;
	// Install both teardown hooks before touching code: either the normal
	// close and the exceptional context stop are available, or neither is.
	KernelPatcher::RouteRequest teardown[] {
		{SharedStop, wrapSharedStop, orgSharedStop},
		{"__ZN33AMDRadeonX6000_AMDAccelVCNContext4stopEv", wrapContextStop, orgContextStop},
	};
	bool routed = patcher.routeMultiple(index, teardown, arrsize(teardown), address, size);
	patcher.clearError();
	if (!routed || MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS)
		return false;

	uint8_t expectedCreate[sizeof(create)], expectedRemove[sizeof(remove)];
	stageContextCall(expectedCreate, sizeof(expectedCreate), createArgs, sizeof(createArgs),
		reinterpret_cast<mach_vm_address_t>(startSharedQueue), true);
	stageContextCall(expectedRemove, sizeof(expectedRemove), removeArgs, sizeof(removeArgs),
		reinterpret_cast<mach_vm_address_t>(removeSharedContext), false);
	bool intact = !memcmp(createSite, create, sizeof(create)) && !memcmp(removeSite, remove, sizeof(remove));
	if (intact) {
		memcpy(createSite, expectedCreate, sizeof(create));
		memcpy(removeSite, expectedRemove, sizeof(remove));
		intact = !memcmp(createSite, expectedCreate, sizeof(create)) &&
		         !memcmp(removeSite, expectedRemove, sizeof(remove));
	}
	if (!intact) {
		// Never leave one half rewritten; the teardown hooks stay inert.
		memcpy(createSite, create, sizeof(create));
		memcpy(removeSite, remove, sizeof(remove));
	}
	auto restored = MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	bool installed = intact && restored == KERN_SUCCESS;
	__atomic_store_n(&contextRefsInstalled, installed, __ATOMIC_RELEASE);
	return installed;
}

bool installSharedBufferSize(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	auto fn = patcher.solveSymbol(index, "_engine_hw_init", address, size);
	patcher.clearError();
	constexpr uint8_t sizeStore[] {0x49, 0xC7, 0x81, 0x68, 0x03, 0, 0, 0x58, 0, 0, 0};
	constexpr uint8_t allocSize[] {0xBE, 0x58, 0, 0, 0};
	if (!fn || fn < address || fn - address > size ||
	    SharedAllocSizeOffset + sizeof(allocSize) > size - (fn - address) ||
	    SharedSizeStoreOffset + sizeof(sizeStore) > size - (fn - address)) {
		LOG("vcnbackend: native shared-size patch site unavailable");
		return false;
	}

	auto p = reinterpret_cast<uint8_t *>(fn);
	if (memcmp(p + SharedSizeStoreOffset, sizeStore, sizeof(sizeStore)) ||
	    memcmp(p + SharedAllocSizeOffset, allocSize, sizeof(allocSize))) {
		LOG("vcnbackend: native shared-size instruction signature differs; no patch applied");
		return false;
	}
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS)
		return false;

	bool matches = !memcmp(p + SharedSizeStoreOffset, sizeStore, sizeof(sizeStore)) &&
	               !memcmp(p + SharedAllocSizeOffset, allocSize, sizeof(allocSize));
	if (matches) {
		p[SharedSizeStoreOffset + 7] = ExtendedSharedBytes;
		p[SharedAllocSizeOffset + 1] = ExtendedSharedBytes;
	}
	auto restored = MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	sharedBufferReady = matches && restored == KERN_SUCCESS;
	LOG("vcnbackend: native shared allocation/zeroing size 0x58 -> 0x5c %s",
	    sharedBufferReady ? "installed" : "not ready");
	return sharedBufferReady;
}

uint64_t wrapFillVmmRegisters(uint64_t vmm, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto result = reinterpret_cast<Fn6>(orgFillVmmRegisters)(vmm, b, c, d, e, f);
	if (!(result & 0xFF) || !vmm || !isMendocinoMmhub())
		return result;

	// The native VMM consumes this object's second table for MMHUB. Fill
	// completes before the VMM is used, so no pointer or readiness is cached.
	auto regs = reinterpret_cast<uint32_t *>(vmm + VmmMmhubRegisters);
	if (regs[0] < VcnMmhubMap[0].oldOffset) {
		LOG("vcnbackend: native VMM MMHUB base did not match; table untouched");
		return result;
	}
	uint32_t nativeBase = regs[0] - VcnMmhubMap[0].oldOffset;
	for (size_t i = 0; i < arrsize(VcnMmhubMap); ++i) {
		if (VcnMmhubMap[i].oldOffset > UINT32_MAX - nativeBase ||
		    regs[i] != nativeBase + VcnMmhubMap[i].oldOffset) {
			LOG("vcnbackend: native MMHUB table mismatch at entry %zu; kept original table", i);
			return result;
		}
	}

	for (size_t i = 0; i < arrsize(VcnMmhubMap); ++i)
		regs[i] = PhysicalMmhubBase + VcnMmhubMap[i].physicalOffset;
	LOG("vcnbackend: translated 214 registers in the native VMM MMHUB table (base %#x)",
	    PhysicalMmhubBase);
	return result;
}

uint8_t *smuDescriptorBuffer(uint64_t engine) {
	if (!engine || !sharedBufferReady)
		return nullptr;
	auto state = *reinterpret_cast<uint8_t **>(engine + 0x10);
	// Only the PSP-backed instance seen in v98.4. The PSP load address is
	// still handled by _engine_initialize when a native client starts a queue.
	if (!state || (state[0] & 0x20) ||
	    *reinterpret_cast<const uint32_t *>(state + 0x268) != 0x30001 ||
	    *reinterpret_cast<const uint32_t *>(state + 0x2a0) != 0x14 ||
	    *reinterpret_cast<const uint32_t *>(state + 0x2e0) != 0 ||
	    *reinterpret_cast<const uint64_t *>(state + 0x368) != ExtendedSharedBytes)
		return nullptr;

	auto mc = *reinterpret_cast<const uint64_t *>(state + 0x378);
	auto shared = *reinterpret_cast<uint8_t **>(state + 0x388);
	if (!mc || !shared || (mc & 0xff) || (reinterpret_cast<uintptr_t>(shared) & 0xff))
		return nullptr;
	return shared;
}

bool publishSmuDescriptor(uint8_t *shared) {
	if (!shared)
		return false;
	auto flags = reinterpret_cast<uint32_t *>(shared);
	uint32_t currentFlags = __atomic_load_n(flags, __ATOMIC_ACQUIRE);
	auto descriptor = reinterpret_cast<uint32_t *>(shared + LegacySharedBytes);
	if (currentFlags & SmuInfoFlag)
		return *descriptor == 1;
	if (*descriptor)
		return false;

	*descriptor = 1;
	__atomic_fetch_or(flags, SmuInfoFlag, __ATOMIC_RELEASE);
	return true;
}

uint64_t wrapVcnHwInit(uint64_t engine, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto result = reinterpret_cast<Fn6>(orgVcnHwInit)(engine, b, c, d, e, f);
	// Native allocation, zeroing and scheduler setup must all have succeeded.
	// Prepare the descriptor on this allocation before returning to the caller.
	if (sharedBufferReady) {
		if (static_cast<uint32_t>(result) != 0) {
			LOG("vcnbackend: native VCN preparation failed (%#x); descriptor untouched", static_cast<uint32_t>(result));
		} else {
			bool prepared = publishSmuDescriptor(smuDescriptorBuffer(engine));
			LOG("vcnbackend: SMU descriptor %s after native allocation", prepared ? "ready" : "withheld");
		}
	}
	return result;
}

uint64_t wrapVcnStart(const char *path, mach_vm_address_t original, uint64_t engine,
                      uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	// A missing descriptor is a failed preparation, never an invented
	// startup result. The native entry is only observed here.
	auto shared = smuDescriptorBuffer(engine);
	bool descriptor = shared && (__atomic_load_n(reinterpret_cast<uint32_t *>(shared), __ATOMIC_ACQUIRE) & SmuInfoFlag) &&
	                  *reinterpret_cast<const uint32_t *>(shared + LegacySharedBytes) == 1;
	LOG("vcnbackend: native %s start; SMU descriptor %s", path, descriptor ? "ready" : "not prepared");
	// vcn_v3_0_start() powers VCN before static or DPG start. Without it the
	// native power handshake and the PSP VCN0 RAM load time out.
	bool powered = smuVcnPower();
	LOG("vcnbackend: PMFW VCN power %s before native %s start", powered ? "up" : "unconfirmed", path);
	auto result = reinterpret_cast<Fn6>(original)(engine, b, c, d, e, f);
	LOG("vcnbackend: native %s start returned %#x", path, static_cast<uint32_t>(result));
	return result;
}

uint64_t wrapStaticInitialize(uint64_t engine, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	return wrapVcnStart("static", orgStaticInitialize, engine, b, c, d, e, f);
}

uint64_t wrapSecureDpgInitialize(uint64_t engine, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	return wrapVcnStart("secure DPG", orgSecureDpgInitialize, engine, b, c, d, e, f);
}

}

bool vcnBackendStartRequested() {
	return checkKernelArgument("-rmbvcnbackend") && checkKernelArgument("-rmbvcnpsptest") &&
	       !checkKernelArgument("-rmbvcn") && !checkKernelArgument("-rmbvcnfirmware") &&
	       !checkKernelArgument("-rmbvcnprepare") && isMendocinoMmhub();
}

// Opt-in VideoToolbox exposure for the controlled test. Only successfully
// installed hooks count; MMHUB translation, descriptor publication and queue
// start happen later, when VideoToolbox requests them.
bool vcnBackendVideoHooksReady() {
	return checkKernelArgument("-rmbvcnvt") && vcnBackendStartRequested() &&
	       __atomic_load_n(&contextRefsInstalled, __ATOMIC_ACQUIRE) && sharedBufferReady &&
	       mmhubHookInstalled && __atomic_load_n(&startHooksInstalled, __ATOMIC_ACQUIRE);
}

void vcnBackendAccelRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	bool startRequested = vcnBackendStartRequested();
	bool legacyMap = checkKernelArgument("-rmbvcnbackend") && checkKernelArgument("-rmbvcnfirmware") &&
	                 !checkKernelArgument("-rmbvcnpsptest") && !checkKernelArgument("-rmbvcn") && isMendocinoMmhub();
	if (!startRequested && !legacyMap)
		return;
	if (startRequested && !accelRouteSeen) {
		bool installed = installContextRefs(patcher, index, address, size);
		LOG("vcnbackend: shared context queue references %s", installed ? "routed" : "not ready");
	}
	accelRouteSeen = true;
	accelRouteIndex = index;
	accelRouteAddress = address;
	accelRouteSize = size;
	// Kext order is not fixed. _engine_hw_init lives in HWLibs, so only that
	// route may prepare the shared size. If HWLibs has not been discovered yet,
	// its own route finishes preparation and re-enters here for MMHUB.
	if (startRequested && !sharedBufferReady) {
		if (!startRouteSeen || !vcnBackendPrepare(patcher, startRouteIndex, startRouteAddress, startRouteSize))
			return;
	}
	if (mmhubHookInstalled || !sharedBufferReady)
		return;
	constexpr const char *FillVmm = "__ZN26AMDRadeonX6000_AMDGFX10VMM15fillVMRegistersEv";
	constexpr const char *PrepareInvalidate =
		"__ZN26AMDRadeonX6000_AMDGFX10VMM26prepareVMInvalidateRequestEP25AMD_VM_INVALIDATE_REQUESTPK22AMD_VM_INVALIDATE_INFOb";
	// 24H241: fill passes VMM+0xef8 to the second hub. The invalidation
	// consumer selects VMM+0xba0+hub*0x358 (0xef8 for the second hub).
	constexpr uint8_t fillSlot[] {0x48, 0x81, 0xc3, 0xf8, 0x0e, 0, 0};
	constexpr uint8_t readSlot[] {0x48, 0x69, 0xc0, 0x58, 0x03, 0, 0, 0x4c, 0x8d, 0x3c, 0x07,
	                             0x49, 0x81, 0xc7, 0xa0, 0x0b, 0, 0};
	if (!matchesAt(patcher, index, address, size, FillVmm, 0x70, fillSlot, sizeof(fillSlot)) ||
	    !matchesAt(patcher, index, address, size, PrepareInvalidate, 0x1f, readSlot, sizeof(readSlot))) {
		LOG("vcnbackend: native VMM table/consumer layout differs; no translation hook");
		return;
	}
	KernelPatcher::RouteRequest request {FillVmm, wrapFillVmmRegisters, orgFillVmmRegisters};
	mmhubHookInstalled = patcher.routeMultiple(index, &request, 1, address, size);
	patcher.clearError();
	LOG("vcnbackend: static MMHUB register-map hook %s; using native VMPT",
	    mmhubHookInstalled ? "installed" : "not installed");
}

bool vcnBackendPrepare(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (vcnBackendStartRequested() && !__atomic_load_n(&contextRefsInstalled, __ATOMIC_ACQUIRE)) {
		LOG("vcnbackend: shared context teardown hooks incomplete; backend withheld");
		return false;
	}
	if (sharedBufferReady)
		return true;
	bool prepOptIn = checkKernelArgument("-rmbvcnprepare") ||
	                 vcnBackendStartRequested() ||
	                 (checkKernelArgument("-rmbvcnbackend") && checkKernelArgument("-rmbvcnfirmware") &&
	                  !checkKernelArgument("-rmbvcnpsptest"));
	if (!prepOptIn ||
	    checkKernelArgument("-rmbvcn") || !isMendocinoVcn()) {
		LOG("vcnbackend: preparation opt-in or physical identity missing; native HW init unchanged");
		return false;
	}
	// _engine_hw_init is a native allocation/zeroing helper used by X6000's
	// AMDVCN3HWEngine::initHardware path. Patch only its size immediates; never
	// route it through a wrapper or synthesize a failure during accelerator init.
	sharedBufferReady = installSharedBufferSize(patcher, index, address, size);
	LOG("vcnprep: native _engine_hw_init flow preserved; shared-buffer size preparation %s",
	    sharedBufferReady ? "ready" : "NOT ready");
	if (sharedBufferReady && accelRouteSeen && !mmhubHookInstalled)
		vcnBackendAccelRoute(patcher, accelRouteIndex, accelRouteAddress, accelRouteSize);
	return sharedBufferReady;
}

void vcnBackendStartRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	startRouteIndex = index;
	startRouteAddress = address;
	startRouteSize = size;
	startRouteSeen = true;
	KernelPatcher::RouteRequest routes[] {
		{"_engine_3_0_static_initialize", wrapStaticInitialize, orgStaticInitialize},
		{"_engine_3_0_dpg_secure_initialize", wrapSecureDpgInitialize, orgSecureDpgInitialize},
		{"_vcn_hw_init", wrapVcnHwInit, orgVcnHwInit},
	};
	// Verify the two PSP-backed entry points against the archived 24H241 ABI.
	constexpr uint8_t staticEntry[] {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xfb};
	constexpr uint8_t dpgEntry[] {0x55, 0x48, 0x89, 0xe5, 0x53, 0x48, 0x83, 0xec, 0x18, 0x48, 0x89, 0xfb};
	constexpr uint8_t hwInitEntry[] {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50,
	                                0x48, 0x89, 0xd3, 0x49, 0x89, 0xf7, 0x49, 0x89, 0xfe};
	if (!matchesAt(patcher, index, address, size, routes[0].symbol, 0, staticEntry, sizeof(staticEntry)) ||
	    !matchesAt(patcher, index, address, size, routes[1].symbol, 0, dpgEntry, sizeof(dpgEntry)) ||
	    !matchesAt(patcher, index, address, size, routes[2].symbol, 0, hwInitEntry, sizeof(hwInitEntry))) {
		LOG("vcnbackend: native start entry signatures differ; backend not prepared");
		return;
	}
	bool routed = patcher.routeMultiple(index, routes, arrsize(routes), address, size);
	patcher.clearError();
	__atomic_store_n(&startHooksInstalled, routed, __ATOMIC_RELEASE);
	if (routed)
		vcnBackendPrepare(patcher, index, address, size);
	else
		LOG("vcnbackend: native start hooks incomplete; backend not prepared");
}
