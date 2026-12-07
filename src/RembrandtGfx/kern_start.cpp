//
//  RembrandtGfx: makes Apple's Navi 23 driver stack run on the Radeon 680M (Rembrandt APU).
//
//  Stage 1 (this file): tracing only. Hooks AMDRadeonX6000HWLibs' TTL init entry points and
//  its event logger and prints what they return, to find where TTL init fails on the APU.
//

#include <IOKit/IODeviceTreeSupport.h>
#include <Headers/plugin_start.hpp>
#include <Headers/kern_api.hpp>
#include <IOKit/IOLib.h>
#include <IOKit/graphics/IOGraphicsTypes.h>
#include <IOKit/pci/IOPCIDevice.h>

#include "rmb.hpp"

static const char *pathHWLibs[] {"/System/Library/Extensions/AMDRadeonX6000HWLibs.kext/Contents/MacOS/AMDRadeonX6000HWLibs"};
static const char *pathFB[] {"/System/Library/Extensions/AMDRadeonX6000Framebuffer.kext/Contents/MacOS/AMDRadeonX6000Framebuffer"};
static const char *pathAccel[] {"/System/Library/Extensions/AMDRadeonX6000.kext/Contents/MacOS/AMDRadeonX6000"};
static const char *pathHWServices[] {"/System/Library/Extensions/AMDRadeonX6000HWServices.kext/Contents/MacOS/AMDRadeonX6000HWServices"};
static const char *pathBacklight[] {"/System/Library/Extensions/AppleBacklight.kext/Contents/MacOS/AppleBacklight"};
static const char *pathPCI[] {"/System/Library/Extensions/IOPCIFamily.kext/Contents/MacOS/IOPCIFamily"};
static const char *pathIOF2[] {"/System/Library/Extensions/IOAcceleratorFamily2.kext/Contents/MacOS/IOAcceleratorFamily2"};
static KernelPatcher::KextInfo kexts[] {
	{"com.apple.kext.AMDRadeonX6000HWLibs", pathHWLibs, arrsize(pathHWLibs), {true}, {}, KernelPatcher::KextInfo::Unloaded},
	{"com.apple.kext.AMDRadeonX6000Framebuffer", pathFB, arrsize(pathFB), {true}, {}, KernelPatcher::KextInfo::Unloaded},
	{"com.apple.kext.AMDRadeonX6000", pathAccel, arrsize(pathAccel), {true}, {}, KernelPatcher::KextInfo::Unloaded},
	{"com.apple.kext.AMDRadeonX6000HWServices", pathHWServices, arrsize(pathHWServices), {true}, {}, KernelPatcher::KextInfo::Unloaded},
	{"com.apple.driver.AppleBacklight", pathBacklight, arrsize(pathBacklight), {true}, {}, KernelPatcher::KextInfo::Unloaded},
	{"com.apple.iokit.IOPCIFamily", pathPCI, arrsize(pathPCI), {true}, {}, KernelPatcher::KextInfo::Unloaded},
	{"com.apple.iokit.IOAcceleratorFamily2", pathIOF2, arrsize(pathIOF2), {true}, {}, KernelPatcher::KextInfo::Unloaded},
};
constexpr size_t BacklightIdx = 4;
constexpr size_t PciIdx = 5;
constexpr size_t IOF2Idx = 6;
static auto &kextHWLibs = kexts[0];

// Only hook functions whose first instructions are position-independent: Lilu copies them into
// the trampoline, so a RIP-relative lea or short jump there breaks the original (seen with
// _DevIsSupportedDevice, whose prologue loads _DeviceCapabilityTbl RIP-relative).
// Check with scripts/hook-safe.py.
#define TRACE_HOOK(name)                                                                     \
	static mach_vm_address_t org_##name;                                                     \
	static uint64_t wrap_##name(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) { \
		LOG(">> " #name "(%llx, %llx)", a, b);                                              \
		auto r = reinterpret_cast<Fn6>(org_##name)(a, b, c, d, e, f);                       \
		LOG("<< " #name " = %llx (lo32 %x)", r, static_cast<uint32_t>(r));                   \
		return r;                                                                            \
	}

TRACE_HOOK(ttl_sw_init)
TRACE_HOOK(ttl_hw_init)
TRACE_HOOK(IpiSwInit)
TRACE_HOOK(IpiHwInit)
TRACE_HOOK(TlsSwInit)
TRACE_HOOK(TlsHwInit)
TRACE_HOOK(psp_sw_init)
TRACE_HOOK(PP_Initialize_internal)
TRACE_HOOK(PHM_Initialize)
TRACE_HOOK(PEM_Initialize)
TRACE_HOOK(PSM_Initialize)
TRACE_HOOK(PECI_Initialize)
TRACE_HOOK(PhwNavi21_Initialize)
TRACE_HOOK(PP_Tables_Initialize)
TRACE_HOOK(PP_ThermalController_Initialize)
TRACE_HOOK(PHM_RegAccessInitialize)
TRACE_HOOK(PP_Navi21_Thermal_Initialize)
TRACE_HOOK(psp_allocate_private_mem)
TRACE_HOOK(psp_ring_init)
TRACE_HOOK(psp_cmd_km_init)
TRACE_HOOK(psp_dtm_init)
TRACE_HOOK(psp_np_fw_init)
TRACE_HOOK(psp_cmd_km_reset)
TRACE_HOOK(psp_tmr_load)
TRACE_HOOK(gc_sw_init)
TRACE_HOOK(gc_get_config)
TRACE_HOOK(gc_set_fw_entry_info)
TRACE_HOOK(gc_init_fcn_ptr_list)
TRACE_HOOK(gc_validate_hw_config_tbl_version)
TRACE_HOOK(psp_hw_init)
TRACE_HOOK(psp_init_pfn_ptr)
TRACE_HOOK(ttlDevCreateInstance)
TRACE_HOOK(ttl_cgs_initialize)
TRACE_HOOK(validateCosInfo)
TRACE_HOOK(ttl_initialize)
static mach_vm_address_t org_TtlInitialize;
static uint64_t wrap_TtlInitialize(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	uint64_t in10 = b ? *reinterpret_cast<const uint64_t *>(b + 0x10) : 0;
	LOG(">> TtlInitialize(%llx, %llx) in10=%llx", a, b, in10);
	auto r = reinterpret_cast<Fn6>(org_TtlInitialize)(a, b, c, d, e, f);
	LOG("<< TtlInitialize = %llx", r);
	return r;
}
TRACE_HOOK(TtlServicesInitialize)
TRACE_HOOK(TtlInitializeCos)
TRACE_HOOK(TtlInitializeGmm)
TRACE_HOOK(TtlInitializeIcm)
TRACE_HOOK(TtlInitializePrm)

// bcs_log(ctx, eventId, phase, a, b): AMD's SWIP event log. Bit 31 of eventId marks an error.
static mach_vm_address_t org_bcs_log;
static uint32_t bcsLogCount;
static uint64_t wrap_bcs_log(uint64_t ctx, uint64_t event, uint64_t phase, uint64_t a, uint64_t b, uint64_t f) {
	if (bcsLogCount < 400 || (event & 0x80000000)) {
		bcsLogCount++;
		LOG("bcs_log event=%08llx phase=%llu a=%llx b=%llx", event & 0xFFFFFFFF, phase & 0xFFFFFFFF, a, b);
	}
	return reinterpret_cast<Fn6>(org_bcs_log)(ctx, event, phase, a, b, f);
}

// Wake POST. auto BM 10-27: after a real S3 the display I/O comes back unpowered (PWRSEQ0 reads 0
// even after its soft reset, panel VDD/HPD never return). The VM never lost APU power, so it didn't
// need more. Apple's VBIOS POST at wake sits in power_up_event (bgm), which the APU wake never runs
// (10-27 12:50: no bcs_log at all at wake, wake = psp_power_up_event). So run vbs_post (ASIC_Init via
// execute_bios_table, like the firmware at cold boot / Linux amdgpu_device_asic_init at resume) once
// ourselves at the start of psp_power_up_event, on the vbs object vbs_hw_init got at boot.
// -rmbnowakepost: off.
bool gWakePost;
static uint64_t gVbs;
static mach_vm_address_t org_vbs_hw_init, org_vbs_post, org_psp_power_up_event;
static uint64_t wrap_vbs_hw_init(uint64_t vbs, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	gVbs = vbs;
	return reinterpret_cast<Fn6>(org_vbs_hw_init)(vbs, b, c, d, e, f);
}
static uint64_t wrap_psp_power_up_event(uint64_t psp, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	if (gWakePost) {
		gWakePost = false;
		vramCrcStep("wake start");
		uint32_t before = mmioRead(0x63db);
		if (checkKernelArgument("-rmbnowakepost") || !gVbs || !org_vbs_post) {
			LOG("wakepost: skipped (vbs %llx post %llx), PWRSEQ0 PERIOD %x", gVbs, (uint64_t)org_vbs_post, before);
		} else {
			LOG("wakepost: PWRSEQ0 PERIOD %x CNTL %x -> vbs_post", before, mmioRead(0x63d9));
			// 10-27 13:00: run with this hook never came back from S3 (fan fast). Get the line to disk
			// first so a hang inside vbs_post shows up as the last line.
			diskLogSync(3000);
			auto r = reinterpret_cast<Fn6>(org_vbs_post)(gVbs, 0, 0, 0, 0, 0);
			LOG("wakepost: vbs_post = %llx, PWRSEQ0 PERIOD %x CNTL %x STATE %x", r & 0xFFFFFFFF, mmioRead(0x63db),
			    mmioRead(0x63d9), mmioRead(0x63da));
			vramCrcStep("after vbs_post");
			diskLogSync(1000);
		}
		pwrseqWakeArm();
	}
	return reinterpret_cast<Fn6>(org_psp_power_up_event)(psp, b, c, d, e, f);
}

// --- Framebuffer ---
// Once the framebuffer initializes, WindowServer opens it right away, but the GPU wrangler only
// sets LoadAccelerator (which the accelerator personality matches on) later. powerUp() then
// sends a PPLIB message to the not-yet-present accelerator and panics. Wait for it instead.
static mach_vm_address_t orgMessageAccelerator, orgDoesAcceleratorExist;
static uint64_t wrapMessageAccelerator(void *ctrl, uint64_t type, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
	auto exists = reinterpret_cast<bool (*)(void *)>(orgDoesAcceleratorExist);
	if (!exists(ctrl)) {
		LOG("messageAccelerator(%llu): accelerator not attached yet, waiting", type);
		for (int i = 0; i < 200 && !exists(ctrl); i++)
			IOSleep(100);
		LOG("messageAccelerator(%llu): accelerator %s", type, exists(ctrl) ? "attached" : "still missing after 20 s");
	}
	auto r = reinterpret_cast<Fn6>(orgMessageAccelerator)(reinterpret_cast<uint64_t>(ctrl), type, a, b, c, d);
	if (r)
		LOG("messageAccelerator(%llu) = %llx", type, r);
	return r;
}

TRACE_HOOK(CtrlStart)
TRACE_HOOK(CtrlInitInternals)
TRACE_HOOK(CtrlPowerUp)
TRACE_HOOK(FbEnableController)
TRACE_HOOK(CreateCoreServices)
TRACE_HOOK(WranglerStart)
static mach_vm_address_t orgVendorAttr;
static uint64_t wrapVendorAttr(uint64_t self, uint64_t attr, uint64_t in, uint64_t inSize, uint64_t out, uint64_t args) {
	LOG(">> wrangler vendor_doDeviceAttribute(attr %llu)", attr & 0xFFFFFFFF);
	auto r = reinterpret_cast<Fn6>(orgVendorAttr)(self, attr, in, inSize, out, args);
	LOG("<< wrangler vendor_doDeviceAttribute(attr %llu) = %llx", attr & 0xFFFFFFFF, r);
	return r;
}

// -rmbheadless: publish no AMD framebuffers. The display engine (DCN 3.1) isn't supported yet, so
// WindowServer stays on the emulated display and the 680M is used as a display-less (Metal) GPU.
static bool gHeadless;
static mach_vm_address_t orgCreateFbStubs;
static uint64_t wrapFbStart(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	LOG("headless: AmdRadeonFramebuffer start declined");
	return 0;
}
static uint64_t wrapCreateFbStubsZero(uint64_t ctrl, uint64_t count, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	LOG("headless: createFbStubs(%llu) -> 0 stubs", count & 0xFF);
	return reinterpret_cast<Fn6>(orgCreateFbStubs)(ctrl, 0, c, d, e, f);
}
// Stages 2 and 3: the headless route and all six write-dropping register hooks are in place.
static bool gFbStagedOk;
// Sub-stage 4a: AmdRadeonFramebuffer::enableController fails without running Apple's code, so the
// DAL (powerUp, mode set, DMCUB, PHY) never starts. IOFramebuffer::open still delivers the
// display-mode notifications around it, which is all the accelerator needs.
//
// Patch 0024. Measured at the boot of 25/11 14:17 (patch 0023): the accelerator became enabled, and
// the first Metal command panicked in AMDHWVMM::endVMPTUpdate()+0x13 with [vmm+0x28] NULL. That
// field (the VM command buffer pool) is written only by AMDHWVMM::setMemoryAllocationsEnabled(true),
// reached only from AMDGraphicsAccelerator::powerUpHW (be3e0c6), which also powers up and starts
// the hardware engines and enables memory allocations. powerUpHW runs only on accelerator message
// 6, which AmdRadeonController::powerUp sends (c0197cf-c0197e9: messageAccelerator(6, &zero, 0, 0))
// and whose only caller is this enableController. So the refusal sends that one message itself,
// once, in the same context Apple sends it, and still does not run powerUp (no PowerPlay, no DAL).
// -rmbnomsg6: don't.
static void s3Sample(const char *when);  // stage 3 measurement, defined below
// What the two accelerator messages change. messageAccelerator: accelerator at [ctrl+0x7960];
// powerUpHW: hardware at [acc+0x1a38], skips everything when [hw+0x30f] is already set;
// AMDHardware::setMemoryAllocationsEnabled: VMM at [hw+0x380]; the VM pool's channel is
// acc[0x1a78 + 8 * [acc+0x1e7c]] (be8444c); AMDHardware::enableInterrupts sets [hw+0x319] (bea9558).
static void accelState4a(uint64_t ctrl, const char *what, const char *when) {
	auto rq = [](uint64_t p, uint32_t o) { return p ? *reinterpret_cast<const volatile uint64_t *>(p + o) : 0ULL; };
	auto rb = [](uint64_t p, uint32_t o) { return p ? uint32_t(*reinterpret_cast<const volatile uint8_t *>(p + o)) : 0xffU; };
	uint64_t acc = rq(ctrl, 0x7960), hw = rq(acc, 0x1a38), vmm = rq(hw, 0x380);
	uint32_t idx = acc ? *reinterpret_cast<const volatile uint32_t *>(acc + 0x1e7c) : 0;
	LOG("4a: %s %s: accel %s hw %s hw+30f %u hw+319 %u accel+1eb8 %u accel flags %x; vmm %s +20 %s +28 %s +30 %s; channel[%u] %s", what, when,
	    acc ? "set" : "NULL", hw ? "set" : "NULL", rb(hw, 0x30f), rb(hw, 0x319), rb(acc, 0x1eb8),
	    acc ? *reinterpret_cast<const volatile uint32_t *>(acc + 0xc78) : 0, vmm ? "set" : "NULL",
	    rq(vmm, 0x20) ? "set" : "NULL", rq(vmm, 0x28) ? "set" : "NULL", rq(vmm, 0x30) ? "set" : "NULL", idx,
	    idx >= 16 ? "index out of range, not read" : rq(acc, 0x1a78 + 8 * idx) ? "set" : "NULL");
}
static uint64_t gCtrl4a;
// Patch 0037. Measured at the boot of 26/11 19:30 (0035): WindowServer composites in software
// (CA::OGL::SWContext) because CoreDisplay finds no display pipes: IOPresentmentGetMap gets no entry,
// since the GPU wrangler lists the GPU with agdc 0 ("Unable to get AGDC information 0x10000003").
// The AGDC nub (AmdAgdcServices) is created only by AmdRadeonController::createAgdc (c01879a), which
// Apple calls at the end of AmdRadeonController::powerUp (+0x361), after accelerator message 6; the
// 4a path never runs powerUp. createAgdc stores the nub in [ctrl+0x7940], then initWithController,
// attach and start on the PCI device; those read only PCI and AsicInfo fields (no DAL). With
// -rmbagdc it is called once, right after message 6 succeeds, only if [ctrl+0x7940] is still NULL.
static mach_vm_address_t orgCreateAgdc;
static void agdcCreate(uint64_t ctrl) {
	auto nub = [ctrl] { return *reinterpret_cast<volatile uint64_t *>(ctrl + 0x7940); };
	if (!orgCreateAgdc) {
		LOG("agdc: AmdRadeonController::createAgdc not resolved, AGDC not created");
		return;
	}
	if (nub()) {
		LOG("agdc: [ctrl+0x7940] already set, createAgdc not called");
		return;
	}
	auto r = reinterpret_cast<uint32_t (*)(uint64_t)>(orgCreateAgdc)(ctrl);
	LOG("agdc: AmdRadeonController::createAgdc = %x; [ctrl+0x7940] %s", r, nub() ? "set" : "NULL");
}
// Patch 0026: with -rmbirqauto the two interrupt steps of patch 0025 run during boot, where Apple's
// AmdRadeonController::powerUp runs them: startInterrupts before accelerator message 6 (c01977f,
// then c0197e9), and message 0x1b on the enableController of the last framebuffer (c0194cc-c019504,
// count [ctrl+0xbc] against the framebuffer count [ctrl+0xbd]). Measured at the boot of 25/11 15:56
// with both steps fired by hand: startInterrupts = 0, ring 0 enabled, no storm, and a Metal command
// went from 16204 ms to 1.6 ms (20 of 20 correct). Without the argument nothing changes: the NVRAM
// triggers stay. Shared with the trigger thread, which keeps the watchdog running.
static volatile bool gIrqDone, gIrqLive, gIrqOk, gMsg1bDone;
static uint64_t gIrqMgr;  // AmdInterruptManager, set once irqStart reaches Apple's call
static bool irqStart(uint64_t ctrl, bool dry);
static void sendMsg1b(uint64_t ctrl, const char *how);
static uint64_t wrapFbEnableControllerRefused(uint64_t fb, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	static bool sent;
	static uint32_t calls;
	bool autoIrq = checkKernelArgument("-rmbirqauto");
	uint64_t ctrl = fb ? *reinterpret_cast<uint64_t *>(fb + 0x8a40) : 0;  // enableController: [fb+0x8a40]->powerUp (bfe0acc)
	if (ctrl)
		gCtrl4a = ctrl;
	calls++;
	if (!sent && ctrl && orgMessageAccelerator && orgDoesAcceleratorExist && !checkKernelArgument("-rmbnomsg6")) {
		sent = true;
		if (autoIrq && !gIrqDone) {
			gIrqDone = true;
			gIrqLive = true;  // watched from here on, even if startInterrupts fails
			gIrqOk = irqStart(ctrl, false);
			if (!gIrqMgr)  // Apple's call was never reached: leave the NVRAM trigger usable
				gIrqDone = gIrqLive = false;
		}
		accelState4a(ctrl, "msg6", "before");
		s3Sample("before msg6");
		uint32_t zero = 0;
		auto r = wrapMessageAccelerator(reinterpret_cast<void *>(ctrl), 6, reinterpret_cast<uint64_t>(&zero), 0, 0, 0);
		LOG("4a: msg6 sent, messageAccelerator(6) = %llx (lo32 %llx)", r, r & 0xFFFFFFFF);
		accelState4a(ctrl, "msg6", "after");
		s3Sample("after msg6");
		if ((r & 0xFFFFFFFF) == 0 && checkKernelArgument("-rmbagdc"))
			agdcCreate(ctrl);
	}
	uint32_t fbs = ctrl ? *reinterpret_cast<uint8_t *>(ctrl + 0xbd) : 0;
	if (autoIrq && ctrl && sent && !gMsg1bDone && gIrqOk && gIrqLive && fbs && calls >= fbs) {
		gMsg1bDone = true;
		LOG("4a: enableController call %u of %u framebuffers: sending message 0x1b, as Apple does on the last one", calls, fbs);
		sendMsg1b(ctrl, "boot");
	}
	// Patch 0028: with -rmbgopfb every stub reports success (CoreDisplay needs all of them open);
	// fb 0 serves the inherited mode, the others are offline (display.cpp gopfb). Apple's DAL still
	// does not run and nothing is written. Without the argument, or with a route missing, as 0027.
	if (displayGopFbOn() && displayGopFbEnable(reinterpret_cast<void *>(fb)) == kIOReturnSuccess) {
		LOG("gopfb: AmdRadeonFramebuffer::enableController -> success without Apple's DAL (call %u, %u framebuffers, location %s)",
		    calls, fbs, reinterpret_cast<IOService *>(fb)->getLocation() ? reinterpret_cast<IOService *>(fb)->getLocation() : "?");
		return kIOReturnSuccess;
	}
	LOG("4a: AmdRadeonFramebuffer::enableController refused (kIOReturnUnsupported), Apple's DAL not run (call %u, %u framebuffers)", calls, fbs);
	return 0xe00002c7;
}
// Patch 0025: the accelerator's interrupts, in Apple's order, fired from SSH instead of at boot.
// Measured at the boot of 25/11 15:14 (patch 0024): the 610M executes Metal commands (buffer filled,
// SDMA0 and GFX channels complete), but completion is only noticed by IOAccel's 5 s progress
// watchdog, because nothing delivers the timestamp interrupts. AmdRadeonController::powerUp, which
// 4a does not run, is the only caller of both steps:
//   c01952f  wl = [ctrl+0xc0]->vt 0x688()
//   c01977f  [ctrl+0x7978]->vt 0x120(wl)   AmdInterruptManager::startInterrupts (bfe49c0): IRQ
//            library init, events registered with the work loop, setEnabled(true), MSI handler
//            installed on the PCI device
//   c01979a  [ctrl+0x5f18] |= 1
//   c0194cc  on the last framebuffer: messageAccelerator(0x1b, NULL, 0, 0), "Controller is
//            enabled, finish initialization" (be417d0): AMDHardware::enableInterrupts
// NVRAM variables, each handled once per boot and ignored for the whole boot if already there when
// the thread starts (so a forgotten one never repeats this at every boot):
//   sudo nvram rmb-irq=1     startInterrupts, IH and GC/SDMA0 register writes pass (display.cpp)
//   sudo nvram rmb-irq=d     the same call with every write still dropped, only logged
//                            (any value not starting with 'd' means pass, "0" included)
//   sudo nvram rmb-msg1b=1   message 0x1b; refused until rmb-irq=1 has run
// The watchdog measures whether the consumer still advances and can briefly mask MSI delivery.
// Defined here, at global scope: display.cpp is wrapped in an anonymous namespace, and a definition
// there leaves these names undefined for the rest of the kext (a kext link accepts that; the first
// use page-faulted in ihSnap, panic of 25/11 15:48).
volatile uint32_t gIrqWriteMode, gIrqWritePassed, gIrqWriteDropped;
static IOLock *gIrqWatchLock;
static IOService *gIhMaskedPci;
static int gIhMaskedSource;
static uint8_t gIhLastSource[32];
static uint32_t gIhAckPointer = UINT32_MAX, gIhAckAdvance, gIhAckRepeat;
// Apple's OSSSYS get-wptr clears bits 18/19 and divides by the 32-byte IV stride.
static constexpr uint32_t IhPointerMask = 0xfff3ffe0;

void ihRecordRing0Ack(uint32_t value) {
	uint32_t pointer = value & IhPointerMask;
	uint32_t last = __atomic_exchange_n(&gIhAckPointer, pointer, __ATOMIC_RELAXED);
	__atomic_add_fetch(pointer == last ? &gIhAckRepeat : &gIhAckAdvance, 1, __ATOMIC_RELAXED);
}
static void ihSnap(const char *when) {
	char irq[200];
	gpuIrqState(irq, sizeof(irq));
	uint32_t c, e, st;
	ihFlushStats(c, e, st);
	LOG("irq %s: IH ring0 cntl %x base %x %x rptr %x wptr %x wpaddr %x %x; ring1 %x/%x/%x ring2 %x/%x/%x; pci %s; ihflush calls %u entries %u stale %u; raw writes passed %u dropped %u",
	    when, mmioRead(0x1120), mmioRead(0x1121), mmioRead(0x1122), mmioRead(0x1123), mmioRead(0x1124), mmioRead(0x1125),
	    mmioRead(0x1126), mmioRead(0x112c), mmioRead(0x112f), mmioRead(0x1130), mmioRead(0x1138), mmioRead(0x113b),
	    mmioRead(0x113c), irq, c, e, st, gIrqWritePassed, gIrqWriteDropped);
	for (uint32_t o = 0xa0; o < 0xe0; o += 8)
		LOG("irq %s: osssys +%x: %x %x %x %x %x %x %x %x", when, o, mmioRead(0x10A0 + o), mmioRead(0x10A1 + o), mmioRead(0x10A2 + o),
		    mmioRead(0x10A3 + o), mmioRead(0x10A4 + o), mmioRead(0x10A5 + o), mmioRead(0x10A6 + o), mmioRead(0x10A7 + o));
	// SOC15 client ids: 4 DCE, 8 SDMA0, 0x12 VMC, 0x14 GRBM_CP (timestamp / EOP), 0x1b UTCL2.
	char cl[224];
	int k = 0;
	cl[0] = 0;
	for (uint32_t i = 0; i < 32 && k < static_cast<int>(sizeof(cl)) - 16; i++) {
		uint32_t total = __atomic_load_n(&gIhClient[i], __ATOMIC_RELAXED);
		if (total)
			k += snprintf(cl + k, sizeof(cl) - static_cast<size_t>(k), " %x:%u", i, total);
	}
	LOG("irq %s: ring entries by client (hex id:count):%s", when, k ? cl : " none");
}
static bool irqStart(uint64_t ctrl, bool dry) {
	auto vt = [](uint64_t o, uint32_t slot) { return (*reinterpret_cast<uint64_t **>(o))[slot / 8]; };
	uint64_t im = *reinterpret_cast<uint64_t *>(ctrl + 0x7978), src = *reinterpret_cast<uint64_t *>(ctrl + 0xc0);
	uint64_t wl = src ? reinterpret_cast<uint64_t (*)(uint64_t)>(vt(src, 0x688))(src) : 0;
	if (!im || !wl) {
		LOG("irq: no interrupt manager (%s) or work loop (%s): not started", im ? "set" : "NULL", wl ? "set" : "NULL");
		return false;
	}
	gIrqMgr = im;
	accelState4a(ctrl, "irq", "before");
	ihSnap("before");
	LOG("irq: calling AmdInterruptManager::startInterrupts, register writes %s; manager flags %x, controller flags %x",
	    dry ? "all DROPPED and logged (rmb-irq=d)" : "to OSSSYS and GC/SDMA0 PASS, the rest dropped", *reinterpret_cast<uint8_t *>(im + 0x78),
	    *reinterpret_cast<uint8_t *>(ctrl + 0x5f18));
	gIrqWriteMode = dry ? 2 : 1;
	auto r = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t)>(vt(im, 0x120))(im, wl);
	*reinterpret_cast<volatile uint8_t *>(ctrl + 0x5f18) |= 1;  // c01979a
	LOG("irq: startInterrupts = %llx; manager flags %x, MSI source index %d, controller flags %x", r & 0xFFFFFFFF,
	    *reinterpret_cast<uint8_t *>(im + 0x78), *reinterpret_cast<int32_t *>(im + 0x58), *reinterpret_cast<uint8_t *>(ctrl + 0x5f18));
	IOSleep(200);
	ihSnap("after");
	return !(r & 0xFFFFFFFF);
}
static constexpr uint64_t IhWindowNs = 100000000;

struct IhSample {
	uint64_t at;
	uint32_t rptr, wptr, calls, entries, stale, advance, repeat;
};

struct IhWindow {
	uint64_t elapsed;
	uint32_t calls, entries, stale, advance, repeat;
	bool high, progress, pending, overflow;
	bool stalled() const { return !progress && (high || pending || overflow); }
};

static IhWindow ihWindow(const IhSample &prior, const IhSample &now) {
	IhWindow w {};
	w.elapsed = now.at - prior.at;
	w.calls = now.calls - prior.calls;
	w.entries = now.entries - prior.entries;
	w.stale = now.stale - prior.stale;
	w.advance = now.advance - prior.advance;
	w.repeat = now.repeat - prior.repeat;
	// Keep the v36 thresholds as rate indicators, scaled by the measured interval.
	w.high = w.calls * IhWindowNs > 2000 * w.elapsed || w.entries * IhWindowNs > 20000 * w.elapsed ||
	         w.repeat * IhWindowNs > 2000 * w.elapsed;
	w.progress = w.advance || ((now.rptr ^ prior.rptr) & IhPointerMask);
	w.pending = (now.rptr ^ now.wptr) & IhPointerMask;
	w.overflow = now.wptr & 1;
	return w;
}

static void irqUnmask(uint64_t now, uint64_t &verifyUntil, uint64_t &lastLog, bool firstTry) {
	// Pair the mask with the same retained PCI source, even across a failed MMIO sample.
	bool inactive = gIhMaskedPci->isInactive();
	IOReturn result = inactive ? kIOReturnOffline : gIhMaskedPci->enableInterrupt(gIhMaskedSource);
	if (result == kIOReturnSuccess || inactive) {
		OSSafeReleaseNULL(gIhMaskedPci);
		verifyUntil = inactive ? 0 : now + 5 * IhWindowNs;
		LOG("irq: WATCHDOG: MSI %d %s", gIhMaskedSource,
		    inactive ? "provider offline" : "unmasked, awaiting RPTR progress");
	} else if (firstTry || now - lastLog >= 5000000000ULL) {
		lastLog = now;
		LOG("irq: WATCHDOG: MSI %d unmask failed (%x), will retry", gIhMaskedSource, result);
	}
}

static void irqWatch() {
	static IhSample previous;
	static uint32_t lastClient[32], attempts;
	static uint64_t stalledNs, stableNs, verifyUntil, lastLog;
	uint64_t now;
	absolutetime_to_nanoseconds(mach_absolute_time(), &now);
	if (diskLogSleeping()) {
		previous = {};
		stalledNs = stableNs = 0;
		return;
	}
	if (!gIrqMgr || !gIrqOk || !gMsg1bDone || gIrqWriteMode != 1)
		return;
	auto pci = *reinterpret_cast<IOService **>(gIrqMgr + 0x30);
	int idx = *reinterpret_cast<int32_t *>(gIrqMgr + 0x58);
	uint32_t control = mmioRead(0x1120), rptr = mmioRead(0x1123), wptr = mmioRead(0x1124);
	constexpr uint32_t Enabled = (1U << 17) | 1U;
	bool valid = control != UINT32_MAX && rptr != UINT32_MAX && wptr != UINT32_MAX && (control & Enabled) == Enabled;
	IhSample sample {now, rptr, wptr, 0, 0, 0, __atomic_load_n(&gIhAckAdvance, __ATOMIC_RELAXED),
	                 __atomic_load_n(&gIhAckRepeat, __ATOMIC_RELAXED)};
	ihFlushStats(sample.calls, sample.entries, sample.stale);
	auto prior = previous;
	previous = valid ? sample : IhSample {};
	uint32_t clients[32];
	for (size_t i = 0; i < arrsize(clients); ++i) {
		uint32_t total = __atomic_load_n(&gIhClient[i], __ATOMIC_RELAXED);
		clients[i] = total - lastClient[i];
		lastClient[i] = total;
	}
	if (gIhMaskedPci) {
		irqUnmask(now, verifyUntil, lastLog, false);
		return;
	}
	if (!valid || !prior.at || now - prior.at < IhWindowNs / 2 || now - prior.at > 4 * IhWindowNs) {
		stalledNs = stableNs = 0;
		return;
	}
	auto w = ihWindow(prior, sample);
	bool recovered = ((rptr ^ prior.rptr) & IhPointerMask) && !w.overflow;
	if (verifyUntil && (recovered || now >= verifyUntil)) {
		LOG("irq: WATCHDOG: MSI %d %s; RPTR %x->%x WPTR %x->%x advances %u", idx,
		    recovered ? "recovery verified" : "enabled, recovery unverified", prior.rptr, rptr, prior.wptr, wptr, w.advance);
		verifyUntil = 0;
	}
	if (!w.stalled()) {
		stalledNs = 0;
		stableNs += w.elapsed;
		if (stableNs >= 10 * IhWindowNs)
			attempts = 0;
	} else {
		stableNs = 0;
		stalledNs += w.elapsed;
	}
	if ((w.high || w.overflow || stalledNs >= 2 * IhWindowNs) && now - lastLog >= 5000000000ULL) {
		lastLog = now;
		char source[256] {};
		size_t n = 0;
		for (size_t i = 0; i < arrsize(clients) && n < sizeof(source) - 22; ++i) {
			if (clients[i])
				n += static_cast<size_t>(snprintf(source + n, sizeof(source) - n, " %zx:%u/%02x", i, clients[i],
				                                 __atomic_load_n(&gIhLastSource[i], __ATOMIC_RELAXED)));
		}
		LOG("irq: WATCHDOG: %s window %llu us, reads %u IVs %u stale %u, RPTR %x->%x WPTR %x->%x, ack advance/same %u/%u overflow %u; client:count/last-src%s",
		    w.progress ? "progress" : "no progress", w.elapsed / 1000, w.calls, w.entries, w.stale,
		    prior.rptr, rptr, prior.wptr, wptr, w.advance, w.repeat, w.overflow, n ? source : " none");
	}
	// Recheck the consumer just before containment. A burst with RPTR progress is never masked.
	if (verifyUntil || !(w.high || w.overflow) || stalledNs < 2 * IhWindowNs || attempts >= 2 || !gIrqWatchLock || !pci || idx < 0 ||
	    pci->isInactive() || ((mmioRead(0x1123) ^ rptr) & IhPointerMask) ||
	    __atomic_load_n(&gIhAckAdvance, __ATOMIC_RELAXED) != sample.advance)
		return;
	int type = 0;
	if (pci->getInterruptType(idx, &type) != kIOReturnSuccess || !(type & kIOInterruptTypePCIMessaged) ||
	    (type & kIOInterruptTypeLevel))
		return;
	++attempts;
	stalledNs = 0;
	LOG("irq: WATCHDOG: MSI %d temporary mask %u/2, ring preserved (RPTR %x WPTR %x)", idx, attempts, rptr, wptr);
	pci->retain();
	IOReturn result = pci->disableInterrupt(idx);
	if (result != kIOReturnSuccess) {
		pci->release();
		LOG("irq: WATCHDOG: MSI %d mask failed (%x)", idx, result);
		return;
	}
	gIhMaskedPci = pci;
	gIhMaskedSource = idx;
	IOSleep(1);
	absolutetime_to_nanoseconds(mach_absolute_time(), &now);
	irqUnmask(now, verifyUntil, lastLog, true);
}
// Shutdown and restart (firmware.cpp powerHandler), before the engines are halted and, on restart,
// before the SMU resets GFX: with the ring and the MSI still live, an interrupt arriving while the
// chip resets would make Apple's handler read the write pointer from a dead register.
void irqStopForShutdown(const char *why) {
	if (gIrqWatchLock)
		IOLockLock(gIrqWatchLock);
	if (gIrqMgr && gIrqLive) {
		gIrqLive = false;
		ihStopNow(why);
		auto pci = *reinterpret_cast<IOService **>(gIrqMgr + 0x30);
		int idx = *reinterpret_cast<int32_t *>(gIrqMgr + 0x58);
		if ((gIhMaskedPci != pci || gIhMaskedSource != idx) && pci && idx >= 0)
			LOG("irq: %s: disableInterrupt(%d) = %x", why, idx, pci->disableInterrupt(idx));
		OSSafeReleaseNULL(gIhMaskedPci);
	}
	if (gIrqWatchLock)
		IOLockUnlock(gIrqWatchLock);
}
// messageAccelerator(0x1b) returns e00002c7 on its success path too (be418cf, right after
// AMDHardware::enableInterrupts); what tells success is [hw+0x319] going to 1.
static void sendMsg1b(uint64_t ctrl, const char *how) {
	accelState4a(ctrl, "msg1b", "before");
	s3Sample("before msg1b");
	auto r = wrapMessageAccelerator(reinterpret_cast<void *>(ctrl), 0x1b, 0, 0, 0, 0);
	LOG("4a: msg1b sent (%s), messageAccelerator(0x1b) = %llx (lo32 %llx; e00002c7 is the normal return)", how, r, r & 0xFFFFFFFF);
	accelState4a(ctrl, "msg1b", "after");
	s3Sample("after msg1b");
	ihSnap("after msg1b");
}
static void msg1bThread(void *, wait_result_t) {
	// -1: absent; otherwise the first byte of the value.
	auto value = [](const char *name) {
		int r = -1;
		auto opts = IORegistryEntry::fromPath("/options", gIODTPlane);
		auto p = opts ? opts->copyProperty(name) : nullptr;
		if (auto d = OSDynamicCast(OSData, p))
			r = d->getLength() ? *static_cast<const uint8_t *>(d->getBytesNoCopy()) : 0;
		else if (auto str = OSDynamicCast(OSString, p))
			r = static_cast<uint8_t>(str->getChar(0));
		else if (p)
			r = 0;
		OSSafeReleaseNULL(p);
		OSSafeReleaseNULL(opts);
		return r;
	};
	// No /options yet: a forgotten variable could not be told from a new request later, so don't arm.
	auto opts = IORegistryEntry::fromPath("/options", gIODTPlane);
	if (!opts) {
		LOG("4a: triggers: /options not published yet, not armed for this boot");
		return;
	}
	opts->release();
	bool ignIrq = value("rmb-irq") >= 0, ignMsg = value("rmb-msg1b") >= 0;
	// Patch 0027: rmb-census repeats the read-only display census each time the variable appears
	// (delete it and set it again for another one). Needs -rmbgopcensus; present at boot = ignored.
	bool censusOn = checkKernelArgument("-rmbgopcensus"), censusSeen = value("rmb-census") >= 0, censusIgn = censusSeen;
	uint32_t censusCount = 0;
	if (ignIrq)
		LOG("4a: triggers: NVRAM variable rmb-irq already present at boot: ignored for this whole boot (sudo nvram -d rmb-irq)");
	if (ignMsg)
		LOG("4a: triggers: NVRAM variable rmb-msg1b already present at boot: ignored for this whole boot (sudo nvram -d rmb-msg1b)");
	LOG("4a: triggers armed for 4 h:%s%s%s", ignIrq ? "" : " rmb-irq=1 (startInterrupts) or rmb-irq=d (dry);",
	    ignMsg ? "" : " rmb-msg1b=1 (message 0x1b, after rmb-irq=1);",
	    checkKernelArgument("-rmbirqauto") ? " -rmbirqauto: both also run during boot" : " boot does neither (-rmbirqauto absent)");
	// The watchdog runs for as long as the ring is alive; the triggers are read for 4 hours.
	for (uint32_t tick = 0;; tick++) {
		bool triggersOpen = tick < 4 * 3600 * 10 && !((ignIrq || gIrqDone) && (ignMsg || gMsg1bDone));
		bool censusOpen = censusOn && tick < 4 * 3600 * 10;
		if (!gIrqLive && !triggersOpen && !censusOpen)
			break;
		IOSleep(100);
		if (gIrqWatchLock)
			IOLockLock(gIrqWatchLock);
		if (gIrqLive) {
			irqWatch();
			if (tick && tick % 600 == 0)
				ihSnap("alive");
		}
		if (gIrqWatchLock)
			IOLockUnlock(gIrqWatchLock);
		if (tick % 10)
			continue;
		if (censusOpen) {
			bool now = value("rmb-census") >= 0;
			if (!now)
				censusIgn = false;  // deleted: the next appearance counts
			else if (!censusSeen && !censusIgn) {
				char when[24];
				snprintf(when, sizeof(when), "on request %u", ++censusCount);
				displayGopCensus(when);
			}
			censusSeen = now;
		}
		if (!triggersOpen)
			continue;
		uint64_t ctrl = gCtrl4a;
		if (!ignIrq && !gIrqDone) {
			int v = value("rmb-irq");
			if (v >= 0 && !gIrqDone) {
				gIrqDone = true;
				if (!ctrl)
					LOG("irq: requested, but no controller was seen by enableController: not started");
				else {
					gIrqLive = v != 'd';  // watch whenever writes may pass, even if startInterrupts fails
					gIrqOk = irqStart(ctrl, v == 'd') && gIrqLive;
				}
			}
		}
		if (!ignMsg && !gMsg1bDone && value("rmb-msg1b") >= 0) {
			gMsg1bDone = true;
			if (!ctrl || !orgMessageAccelerator || !orgDoesAcceleratorExist)
				LOG("4a: msg1b: requested, but no controller seen by enableController or messageAccelerator not hooked: not sent");
			else if (!(gIrqLive && gIrqOk) && !checkKernelArgument("-rmbmsg1bfree"))
				LOG("4a: msg1b: refused: startInterrupts has not run with its writes passing (rmb-irq=1 first), or the ring was stopped");
			else
				sendMsg1b(ctrl, "NVRAM");
		}
	}
	LOG("4a: triggers: thread done");
}
// Stage 2 / 3 fallback, used only when the headless routes or write-blocking register hooks could not all be installed.
static uint64_t wrapCtrlStartDeclined(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	LOG("stage %u: AmdRadeonController start declined (headless or register hooks missing)", rmbStage());
	return 0;
}

// AmdAsicInfoNavi2::populateDeviceInfo takes device id (bits 15:0) and revision (27:24) from
// mmRCC_DEV0_EPF0_STRAP0 = 0xd31, an NBIO 2.3 (Navi) offset; on Rembrandt (NBIO 7.2) that is a
// different register (reads "Device 0xff00, revNo 15"), so CAIL's caps lookup fails and the Metal
// driver sees an unknown prototype (it then encodes zero-sized dispatches). Report Navi 23 instead.
// Fields: +0x60 family, +0x64 device, +0x68 revNo, +0x6c emuRevNo (= revNo + per-ASIC base).
static mach_vm_address_t orgPopulateDeviceInfo;
static uint64_t wrapPopulateDeviceInfo(uint64_t that, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgPopulateDeviceInfo)(that, b, c, d, e, f);
	auto info = reinterpret_cast<uint8_t *>(that);
	auto &dev = *reinterpret_cast<uint32_t *>(info + 0x64), &rev = *reinterpret_cast<uint32_t *>(info + 0x68),
		 &emu = *reinterpret_cast<uint32_t *>(info + 0x6c);
	LOG("asicinfo: strap says device %x rev %u emu %u; reporting device 73ff rev 0 emu %u", dev, rev, emu, emu - rev);
	emu -= rev;
	dev = 0x73ff;
	rev = 0;
	return r;
}

// AmdAsicInfoNavi2::populateXGmiConfig reads MC_VM_XGMI_LFB_CNTL/SIZE, MC_VM_FB_LOCATION_BASE/TOP
// and MC_VM_FB_OFFSET at MMHUB 2.0 offsets (0x1a867.. ); Rembrandt's MMHUB 2.3 has other offsets, so
// DAL got FB base 0x100000000 and built bad DMUB data windows. Use GC's copies (GCMC_VM_FB_*,
// same values) and one XGMI node. Fields: +0x138 node id, +0x13c nodes, +0x140 base, +0x144 top,
// +0x148 node segment size, +0x14c FB offset (all in 16 MB units).
static mach_vm_address_t orgPopulateXGmiConfig;
static uint64_t wrapPopulateXGmiConfig(uint64_t that, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgPopulateXGmiConfig)(that, b, c, d, e, f);
	auto u = [&](uint32_t off) -> uint32_t & { return *reinterpret_cast<uint32_t *>(that + off); };
	constexpr uint32_t GC0 = 0x1260;
	uint32_t base = mmioRead(GC0 + 0x16fc) & 0xFFFFFF, top = mmioRead(GC0 + 0x16fd) & 0xFFFFFF,
			 off = mmioRead(GC0 + 0x16e7) & 0xFFFFFF;
	LOG("asicinfo: MMHUB2.0 FB regs gave base %x top %x offset %x nodes %u; using GCMC base %x top %x offset %x",
		u(0x140), u(0x144), u(0x14c), u(0x13c), base, top, off);
	u(0x138) = 0;
	u(0x13c) = 1;
	u(0x140) = base;
	u(0x144) = top;
	u(0x14c) = off;
	return r;
}

// HDMI 2.0 TMDS above 340 MHz (scrambling) gives the LG TV no signal (4K60 RGB, 594 MHz), while 4K60
// YCbCr 4:2:0 (297 MHz) works. Cap the link encoders' max_hdmi_pixel_clock (encoder_feature_support
// {flags 0xf, deep color 12 bpc, 600000 kHz, ...} in __TEXT,__const, one per DCN generation) at
// 340000 so DAL rejects >340 MHz timings and picks 4:2:0 / lower depth. `-rmbhdmi6g` = keep 600 MHz.
static void capHdmiPixelClock(mach_vm_address_t address, size_t size) {
	if (checkKernelArgument("-rmbhdmi6g"))
		return;
	static const uint8_t find[] {0x0f, 0, 0, 0, 0x04, 0, 0, 0, 0xc0, 0x27, 0x09, 0x00, 0x01};
	constexpr uint32_t capKhz = 340000;
	auto p = reinterpret_cast<uint8_t *>(address);
	size_t n = 0;
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) {
		LOG("hdmi: kernel writing failed");
		return;
	}
	for (size_t i = 0; i + sizeof(find) <= size; i++) {
		if (memcmp(p + i, find, sizeof(find)))
			continue;
		memcpy(p + i + 8, &capKhz, sizeof(capKhz));
		n++;
	}
	MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	LOG("hdmi: max_hdmi_pixel_clock 600000 -> %u in %zu encoder feature tables", capKhz, n);
}

// Navi23 DAL (res_cap_dcn302 in __TEXT,__const) has 5 pipes; Rembrandt DCN 3.1.2 has 4. A wide
// scaled mode (LG 4K "looks like" 2xxx: 6400 px source) made DAL pipe-split onto pipe 4 → MPCC1
// BOT_SEL=4 = nonexistent MPCC, both MPCCs stuck BUSY, panel black + LG green, WindowServer hung
// (auto-1020-1104; also the mpc2_assert_idle_mpcc reg 908d = MPCC4 timeouts). Patch
// num_timing_generator/num_opp/num_video_plane 5 -> 4 (pipe_count and MPC count follow). `-rmbpipes5` = keep.
static void capPipes(mach_vm_address_t address, size_t size) {
	if (checkKernelArgument("-rmbpipes5"))
		return;
	static const uint32_t find[] {5, 5, 5, 5, 5, 0, 1, 5, 16, 5};
	static const uint32_t pipes = 4;
	auto p = reinterpret_cast<uint8_t *>(address);
	size_t n = 0;
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) {
		LOG("pipes: kernel writing failed");
		return;
	}
	for (size_t i = 0; i + sizeof(find) <= size; i += 4) {
		if (memcmp(p + i, find, sizeof(find)))
			continue;
		for (size_t f = 0; f < 3; f++)
			memcpy(p + i + f * 4, &pipes, sizeof(pipes));
		n++;
	}
	// dcn302_resource_construct hardcodes pipe_count (hubp/dpp loops) and mpcc_count:
	// movabs $0xffffffff00000005, %rcx; mov %rcx, 0x2a8(%r13); movl $5, 0x378(%r13).
	// Left at 5 they index timing_generators[4] (NULL) in init_pipes and MPCC4.
	static const uint8_t code[] {0x48, 0xb9, 0x05, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
		0x49, 0x89, 0x8d, 0xa8, 0x02, 0x00, 0x00, 0x41, 0xc7, 0x85, 0x78, 0x03, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00};
	size_t c = 0;
	for (size_t i = 0; i + sizeof(code) <= size; i++) {
		if (memcmp(p + i, code, sizeof(code)))
			continue;
		p[i + 2] = pipes;
		p[i + 24] = pipes;
		c++;
	}
	MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	LOG("pipes: res_cap_dcn302 timing generators/opp/planes 5 -> %u in %zu tables, pipe/mpcc count in %zu places", pipes, n, c);
}

// Bare metal: the IH wptr WRITEBACK in RAM stays at the first value (0x20) while MMIO IH_RB_WPTR
// moves on (0x40..). The OSSSYS 5 get-wptr op (fb 15.8.1 0x1e2cf6) reads the writeback when ring
// flag +0xe4 bit 1 is set, so the handler sees rptr == wptr, "re-arms" by writing IH_RB_RPTR = 0x20,
// and with RPTR_REARM on the IH fires again at once: 9499 rptr writes in 58 ms on CPU 0 (eoi0 boot
// 10-25 17:xx) = CPU 0 never leaves the GPU interrupt -> NVMe/xHCI MSIs starve -> disk stall.
// Take the op's own MMIO branch: testb $2,0xe4(%rsi); jne <writeback> -> nop the jne.
// `-rmbihwb` = keep the writeback read.
// 10-25 bare-metal desktop boot (ihwptr on): interrupts flow again, but 34 GPU "event timeout ...
// not hung" and ~360 VM faults in 6 min (last VM run: 0 and 0) and a sluggish desktop. The IH
// writes its ring with MC_SPACE 1 (bus address); on bare metal those writes reach DRAM without
// snooping the CPU caches (wptr writeback stayed stale), so the ring ENTRIES the driver reads can be
// stale cache lines too = lost/old interrupts. In the VM the IOMMU forced coherency. Route both
// get-wptr copies: after the original reads the new wptr, clflush the entries old wptr..new wptr
// (re-reading them to count how many were stale in the cache). `-rmbnoihflush` = off.
namespace {
using IhGetWptr = int (*)(void *, uint8_t *);
IhGetWptr gOrgIhGetWptr[2];
volatile uint32_t gIhFlushEntries, gIhFlushStale, gIhFlushCalls;
}  // namespace
volatile uint32_t gIhClient[32], gIhDceSrc[256];
namespace {

void ihFlush(uint8_t *ring, uint32_t from, uint32_t to) {
	auto base = *reinterpret_cast<uint8_t **>(ring);
	uint32_t count = *reinterpret_cast<uint32_t *>(ring + 0x2c), esz = *reinterpret_cast<uint32_t *>(ring + 0x30);
	if (!base || !count || esz != 32 || from >= count || to >= count)
		return;
	uint32_t n = 0, stale = 0;
	for (uint32_t i = from; i != to && n < count; i = (i + 1) % count, n++) {
		auto e = reinterpret_cast<volatile uint64_t *>(base + i * esz);
		uint64_t a = e[0], b = e[1], c = e[2], d = e[3];
		asm volatile("clflush (%0)" ::"r"(e) : "memory");
		asm volatile("mfence" ::: "memory");
		if (e[0] != a || e[1] != b || e[2] != c || e[3] != d)
			stale++;
		// presdiag: SOC15 IV dw0 = client_id[7:0] | src_id[15:8]; DCE (DCN) client = 4.
		uint32_t dw0 = static_cast<uint32_t>(e[0]);
		uint32_t client = dw0 & 0x1f;
		__atomic_store_n(&gIhLastSource[client], static_cast<uint8_t>(dw0 >> 8), __ATOMIC_RELAXED);
		__atomic_add_fetch(&gIhClient[client], 1, __ATOMIC_RELAXED);
		if ((dw0 & 0xff) == 4)
			gIhDceSrc[(dw0 >> 8) & 0xff]++;
	}
	if (n)
		__atomic_add_fetch(&gIhFlushEntries, n, __ATOMIC_RELAXED);
	if (stale)
		__atomic_add_fetch(&gIhFlushStale, stale, __ATOMIC_RELAXED);
	__atomic_add_fetch(&gIhFlushCalls, 1, __ATOMIC_RELAXED);
}

template <int N>
int wrapIhGetWptr(void *ih, uint8_t *ring) {
	uint32_t old = *reinterpret_cast<uint32_t *>(ring + 0x44);
	int r = gOrgIhGetWptr[N](ih, ring);
	if (r)
		ihFlush(ring, old, *reinterpret_cast<uint32_t *>(ring + 0x44));
	return r;
}
}  // namespace

void ihFlushStats(uint32_t &calls, uint32_t &entries, uint32_t &stale) {
	calls = __atomic_load_n(&gIhFlushCalls, __ATOMIC_RELAXED);
	entries = __atomic_load_n(&gIhFlushEntries, __ATOMIC_RELAXED);
	stale = __atomic_load_n(&gIhFlushStale, __ATOMIC_RELAXED);
}

static void ihMmioWptr(KernelPatcher &patcher, mach_vm_address_t address, size_t size) {
	if (checkKernelArgument("-rmbihwb"))
		return;
	// testb $2,0xe4(%rsi); jne +0xd; mov $0x1124,%esi; call *0x43b0(%rdi); jmp +6; mov 0x48(%rbx),%rax; mov (%rax),%eax
	static const uint8_t find[] {0xf6, 0x86, 0xe4, 0x00, 0x00, 0x00, 0x02, 0x75, 0x0d, 0xbe, 0x24, 0x11, 0x00, 0x00,
		0xff, 0x97, 0xb0, 0x43, 0x00, 0x00, 0xeb, 0x06, 0x48, 0x8b, 0x43, 0x48, 0x8b, 0x00};
	auto p = reinterpret_cast<uint8_t *>(address);
	size_t n = 0;
	uint8_t *fns[2] {};
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) {
		LOG("ihwptr: kernel writing failed");
		return;
	}
	for (size_t i = 0; i + sizeof(find) <= size; i++) {
		if (memcmp(p + i, find, sizeof(find)))
			continue;
		p[i + 7] = 0x90;
		p[i + 8] = 0x90;
		if (n < 2)
			fns[n] = p + i - 9;
		n++;
	}
	MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	LOG("ihwptr: IH get-wptr reads MMIO IH_RB_WPTR, not the RAM writeback, in %zu places", n);
	if (checkKernelArgument("-rmbnoihflush"))
		return;
	// push rbp; mov rsp,rbp; push rbx; push rax; mov rsi,rbx
	static const uint8_t prologue[] {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xf3};
	static const IhGetWptr wraps[2] {wrapIhGetWptr<0>, wrapIhGetWptr<1>};
	size_t routed = 0;
	for (size_t k = 0; k < n && k < 2; k++) {
		if (memcmp(fns[k], prologue, sizeof(prologue))) {
			LOG("ihflush: get-wptr #%zu prologue mismatch", k);
			continue;
		}
		gOrgIhGetWptr[k] = reinterpret_cast<IhGetWptr>(
		    patcher.routeFunction(reinterpret_cast<mach_vm_address_t>(fns[k]), reinterpret_cast<mach_vm_address_t>(wraps[k]), true));
		patcher.clearError();
		routed += gOrgIhGetWptr[k] != nullptr;
	}
	LOG("ihflush: new IH ring entries clflushed before the driver reads them (%zu of %zu get-wptr routed)", routed, n);
}

// System Settings > Displays: every panel size but the native one did nothing when clicked
// (auto-1024-1257 DisplaysExt "Requested mode (13) is not safe. Displaying the sheet." and no sheet
// ever showed). Mode safety = IODisplayWrangler::getFlagsForDisplayMode -> fb connectFlags into
// flags = 0, and AmdRadeonFramebuffer::connectFlags is an empty stub (push rbp; mov rsp,rbp;
// xor eax,eax; pop rbp; ret) -> no Valid/Safe bit for any mode. Report Valid|Safe like IODisplay's
// default for drivers without connectFlags. With that the 16:10 sizes switch, but IOGraphicsLib
// still strips Safe from the AMD 4:3/16:9 list modes (1920x1080, 1600x1200, 1280x1024 ...) and
// one click on such a size leaves the pane waiting on a sheet that never shows (auto-1024-1355:
// every later click ignored). extGetInformationForDisplayMode ORs our flags in, so add NeverShow
// to every mode that isn't 16:10 like the panel: the pane offers only sizes that switch, as on a
// real built-in display. `-rmbnosafemodes` = keep the stub, `-rmbshowallmodes` = no NeverShow.
static uint8_t *gConnectFlags;
static mach_vm_address_t gFbModeInfo;
static bool gShowAllModes;

void safeModesLog() {
	if (gConnectFlags)
		LOG("safemodes: connectFlags now %02x %02x %02x %02x %02x %02x", gConnectFlags[0], gConnectFlags[1],
		    gConnectFlags[2], gConnectFlags[3], gConnectFlags[4], gConnectFlags[5]);
	else
		LOG("safemodes: connectFlags never resolved");
}

static IOReturn wrapConnectFlags(void *fb, IOIndex connectIndex, IODisplayModeID mode, UInt32 *flags) {
	*flags = kDisplayModeValidFlag | kDisplayModeSafeFlag;
	if (gShowAllModes || !gFbModeInfo)
		return kIOReturnSuccess;
	IODisplayModeInformation info {};
	auto r = reinterpret_cast<IOReturn (*)(void *, IODisplayModeID, IODisplayModeInformation *)>(gFbModeInfo)(fb, mode, &info);
	bool hide = r == kIOReturnSuccess && info.nominalWidth && info.nominalHeight &&
	            info.nominalWidth * 10 != info.nominalHeight * 16;
	if (hide)
		*flags |= kDisplayModeNeverShowFlag;
	static IODisplayModeID logged[64];
	static unsigned nlogged;
	bool seen = false;
	for (unsigned i = 0; i < nlogged && !seen; i++)
		seen = logged[i] == mode;
	if (!seen && nlogged < arrsize(logged)) {
		logged[nlogged++] = mode;
		LOG("safemodes: mode %x %ux%u (info %x) -> flags %x%s", mode, info.nominalWidth, info.nominalHeight, r,
		    *flags, hide ? " (hidden, not 16:10)" : "");
	}
	return kIOReturnSuccess;
}

static void safeModes(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (checkKernelArgument("-rmbnosafemodes"))
		return;
	gShowAllModes = checkKernelArgument("-rmbshowallmodes");
	auto fn = patcher.solveSymbol(index, "__ZN35AMDRadeonX6000_AmdRadeonFramebuffer12connectFlagsEiiPj", address, size);
	patcher.clearError();
	gFbModeInfo = patcher.solveSymbol(index,
		"__ZN35AMDRadeonX6000_AmdRadeonFramebuffer28getInformationForDisplayModeEiP24IODisplayModeInformation", address, size);
	patcher.clearError();
	static const uint8_t stub[] {0x55, 0x48, 0x89, 0xe5, 0x31, 0xc0, 0x5d, 0xc3};
	auto p = reinterpret_cast<uint8_t *>(fn);
	gConnectFlags = p;
	if (!p || memcmp(p, stub, sizeof(stub))) {
		LOG("safemodes: connectFlags %s, not patched", p ? "is not the empty stub" : "not found");
		return;
	}
	// The stub is 8 bytes: a short (5-byte) route fits, no original needed.
	KernelPatcher::RouteRequest req {"__ZN35AMDRadeonX6000_AmdRadeonFramebuffer12connectFlagsEiiPj", wrapConnectFlags};
	if (!patcher.routeMultiple(index, &req, 1, address, size)) {
		LOG("safemodes: route failed (err %d)", patcher.getError());
		patcher.clearError();
		return;
	}
	LOG("safemodes: AmdRadeonFramebuffer::connectFlags -> Valid|Safe, non-16:10 modes %s (modeinfo %s)",
	    gShowAllModes ? "shown" : "NeverShow", gFbModeInfo ? "found" : "NOT found");
}

static void processFramebuffer(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	// Stages 2 and 3: headless always; of the code patches only the pipe count (DAL builds its
	// resource pool in software); register hooks in write-dropping mode; no mode or display hooks.
	// Stage 3 adds the IH wptr patch: with the accelerator running, a GPU interrupt must not storm.
	bool s3 = rmbStage() == 3, s2 = rmbStage() == 2 || s3, s2WritesBlocked = false;
	if (!s2)
		capHdmiPixelClock(address, size);
	capPipes(address, size);
	if (!s2) {
		ihMmioWptr(patcher, address, size);
		safeModes(patcher, index, address, size);
	} else {
		if (s3)
			ihMmioWptr(patcher, address, size);
		s2WritesBlocked = displayRouteStage2(patcher, index, address, size);
	}
	// Sub-stage 4a (patch 0023): stage 3 plus -rmbfbstubs keeps Apple's framebuffer stubs, so that
	// the accelerator gets its display-mode notification and becomes enabled. Register writes stay
	// dropped and enableController is refused: the DAL does not run. See display.cpp stage4aOpen.
	bool fbStubs = s3 && checkKernelArgument("-rmbfbstubs");
	gHeadless = (s2 && !fbStubs) || checkKernelArgument("-rmbheadless");
	if (fbStubs && !gHeadless) {
		gFbStagedOk = s2WritesBlocked;
		LOG("4a: framebuffer stubs kept (-rmbfbstubs); 6 write-dropping register hooks %s; enableController will be refused",
		    s2WritesBlocked ? "installed" : "MISSING: controller start will be declined");
		if (s2WritesBlocked) {
			gIrqWatchLock = IOLockAlloc();
			if (!gIrqWatchLock)
				LOG("irq: WATCHDOG: recovery lock unavailable, sampling only");
			displayRouteGopFb(patcher, index, address, size);  // patch 0028: nothing without -rmbgopfb
			displayStage4aOpen(patcher, index, address, size);
			thread_t t;
			if (kernel_thread_start(msg1bThread, nullptr, &t) == KERN_SUCCESS)
				thread_deallocate(t);
		}
	}
	if (gHeadless) {
		KernelPatcher::RouteRequest fbReq {"__ZN35AMDRadeonX6000_AmdRadeonFramebuffer5startEP9IOService", wrapFbStart};
		KernelPatcher::RouteRequest stubReq {"__ZN34AMDRadeonX6000_AmdRadeonController13createFbStubsEh", wrapCreateFbStubsZero, orgCreateFbStubs};
		bool fbOk = patcher.routeMultiple(index, &fbReq, 1, address, size);
		if (!fbOk)
			LOG("headless: failed to route framebuffer start (err %d)", patcher.getError());
		patcher.clearError();
		bool stubOk = patcher.routeMultiple(index, &stubReq, 1, address, size);
		if (!stubOk)
			LOG("headless: failed to route createFbStubs (err %d)", patcher.getError());
		patcher.clearError();
		if (fbOk && stubOk) {
			LOG("headless: framebuffers disabled (0 stubs)");
			gFbStagedOk = s2WritesBlocked;
		}
	}
	KernelPatcher::RouteRequest traces[] {
		{"__ZN34AMDRadeonX6000_AmdRadeonController5startEP9IOService", s2 && !gFbStagedOk ? wrapCtrlStartDeclined : wrap_CtrlStart, org_CtrlStart},
		{"__ZN34AMDRadeonX6000_AmdRadeonController19initializeInternalsEP9IOService", wrap_CtrlInitInternals, org_CtrlInitInternals},
		{"__ZN34AMDRadeonX6000_AmdRadeonController7powerUpEv", wrap_CtrlPowerUp, org_CtrlPowerUp},
		{"__ZN35AMDRadeonX6000_AmdRadeonFramebuffer16enableControllerEv",
		 fbStubs && !gHeadless ? wrapFbEnableControllerRefused : wrap_FbEnableController, org_FbEnableController},
		{"__ZN40AMDRadeonX6000_AmdRadeonControllerNavi2328createControllerCoreServicesEv", wrap_CreateCoreServices, org_CreateCoreServices},
		{"__ZN29AMDRadeonX6000_AmdGpuWrangler5startEP9IOService", wrap_WranglerStart, org_WranglerStart},
		{"__ZN31AMDRadeonX6000_AmdAsicInfoNavi218populateDeviceInfoEv", wrapPopulateDeviceInfo, orgPopulateDeviceInfo},
		{"__ZN31AMDRadeonX6000_AmdAsicInfoNavi218populateXGmiConfigEv", wrapPopulateXGmiConfig, orgPopulateXGmiConfig},
		{"__ZN29AMDRadeonX6000_AmdGpuWrangler24vendor_doDeviceAttributeEjPmmS0_S0_P25IOExternalMethodArguments", wrapVendorAttr, orgVendorAttr},
	};
	if (!s2)
		displayRoute(patcher, index, address, size);
	for (auto &r : traces) {
		if (!patcher.routeMultiple(index, &r, 1, address, size))
			LOG("failed to route %s (err %d)", r.symbol, patcher.getError());
		patcher.clearError();
	}
	orgDoesAcceleratorExist = patcher.solveSymbol(index, "__ZNK34AMDRadeonX6000_AmdRadeonController20doesAcceleratorExistEv", address, size);
	patcher.clearError();
	if (checkKernelArgument("-rmbagdc")) {
		orgCreateAgdc = patcher.solveSymbol(index, "__ZN34AMDRadeonX6000_AmdRadeonController10createAgdcEv", address, size);
		LOG("agdc: createAgdc %s", orgCreateAgdc ? "resolved" : "NOT resolved");
		patcher.clearError();
	}
	KernelPatcher::RouteRequest req {"__ZNK34AMDRadeonX6000_AmdRadeonController18messageAcceleratorE25_eAMDAccelIOFBRequestTypePvS1_S1_",
		wrapMessageAccelerator, orgMessageAccelerator};
	if (!orgDoesAcceleratorExist || !patcher.routeMultiple(index, &req, 1, address, size))
		LOG("failed to hook messageAccelerator (err %d)", patcher.getError());
	else
		LOG("framebuffer hooks installed");
	patcher.clearError();
}

// The 680M sits on the SoC's internal fabric, not behind a PCIe link of its own, so the
// dGPU-only link checks in pcie_ip_sw_init (check_pcie_link_status / check_root_pcie_link_speed)
// fail and abort bgm_create (event 0xc00c020b). There is no link to manage: report success.
static uint64_t wrap_pcie_ip_sw_init(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	LOG("pcie_ip_sw_init: skipped (APU has no discrete PCIe link)");
	return 0;
}

// Mendocino IP discovery revisions that fall outside HWLibs 15.8.1's lookup tables are normalized
// right after _parse_ip_discovery_v2_tbl populates ipconfig (19 slots of 0x260 bytes at +0x20),
// so BGM, GVM (both init and exit), SDMA, MES and DMCUB see compatible Rembrandt revisions.
// The real GC version (0xa0307) is preserved in gRealGcVersion for golden.cpp and stage3Preflight.
static uint32_t gRealGcVersion;
static mach_vm_address_t org_parse_ip_discovery_v2_tbl;
static uint64_t wrap_parse_ip_discovery_v2_tbl(uint64_t ipcfg, uint64_t tbl, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(org_parse_ip_discovery_v2_tbl)(ipcfg, tbl, c, d, e, f);
	if ((r & 0xFFFFFFFF) == 0 && ipcfg) {
		uint32_t nslots = *reinterpret_cast<const uint32_t *>(ipcfg + 0x1c);
		if (nslots > 32)
			nslots = 32;
		for (uint32_t slot = 0; slot < nslots; slot++) {
			auto entry = reinterpret_cast<uint8_t *>(ipcfg + 0x20 + slot * 0x260);
			uint32_t bt = *reinterpret_cast<const uint32_t *>(entry + 0x00);
			uint32_t ninst = *reinterpret_cast<const uint32_t *>(entry + 0x04);
			if (ninst > 10)
				ninst = 10;
			for (uint32_t inst = 0; inst < ninst; inst++) {
				auto v = reinterpret_cast<uint32_t *>(entry + 0x08 + inst * 0x3c);
				uint32_t maj = v[0] & 0xFFFF, min = v[1] & 0xFFFF, rev = v[2] & 0xFFFF, newRev = rev;
				if (bt == 61 && maj == 6 && min == 0 && rev == 1)
					newRev = 0;  // PCIE 6.0.1 -> 6.0.0
				else if (bt == 7 && maj == 13 && min == 0 && rev == 9)
					newRev = 1;  // SMUIO 13.0.9 -> 13.0.1 (Rembrandt APU line)
				else if (bt == 70 && maj == 10 && min == 0 && rev == 1)
					newRev = 0;  // UMC 10.0.1 -> 10.0.0
				else if (bt == 11 && maj == 10 && min == 3 && rev == 7) {
					gRealGcVersion = (maj << 16) | (min << 8) | rev;
					newRev = 3;  // GC 10.3.7 -> 10.3.3 (GVM vm_10_3_3 & MES < 10.3.6)
				} else if (bt == 35 && maj == 5 && min == 2 && rev == 7)
					newRev = 3;  // SDMA 5.2.7 -> 5.2.3
				else if (bt == 16 && maj == 3 && min == 1 && rev == 6)
					newRev = 2;  // DMU/DCN 3.1.6 -> 3.1.2
				if (newRev != rev) {
					v[2] = (v[2] & ~0xFFFFu) | newRev;
					LOG("ipdisc-norm: bt %u/%u %u.%u.%u -> %u.%u.%u", bt, inst, maj, min, rev, maj, min, newRev);
				}
			}
		}
	}
	return r;
}

// DeviceCapabilityTbl is keyed by (device id, internal revision, external/PCI revision). All
// Navi 23 (0x73FF) rows have internal revision 0; Rembrandt reports its own, so no row matches.
// Look up the Navi 23 row with internal revision 0 and the real PCI revision.
static mach_vm_address_t org_ttlSetDeviceCapabilityEntry;
// What HWLibs' software init showed at this boot, for the stage 3 preflight (-1 / 0 = not seen).
static int64_t gSawCapEntry = -1, gSawPspInit = -1;
static uint32_t gSawPspMajor, gSawGcVersion;
uint32_t gcHwVersion() { return gRealGcVersion ? gRealGcVersion : gSawGcVersion; }
static uint64_t wrap_ttlSetDeviceCapabilityEntry(uint64_t ctx, uint64_t dev, uint64_t intRev, uint64_t extRev, uint64_t e, uint64_t f) {
	LOG("ttlSetDeviceCapabilityEntry(dev %llx, internal rev %llx, external rev %llx) -> using internal rev 0",
		dev & 0xFFFFFFFF, intRev & 0xFFFFFFFF, extRev & 0xFFFFFFFF);
	auto r = reinterpret_cast<Fn6>(org_ttlSetDeviceCapabilityEntry)(ctx, dev, 0, extRev, e, f);
	LOG("ttlSetDeviceCapabilityEntry = %llx", r & 0xFF);
	gSawCapEntry = r & 0xFF;
	return r;
}

// IP discovery entry (0x260 bytes): +0x0 hw id, +0x8 major, +0xC minor, +0x10 revision.
static mach_vm_address_t org_get_hw_revision;
static uint64_t wrap_get_hw_revision(uint64_t maj, uint64_t min, uint64_t rev, uint64_t d, uint64_t e, uint64_t f) {
	LOG("get_hw_revision(%llu.%llu.%llu)", maj & 0xFFFF, min & 0xFFFF, rev & 0xFFFF);
	return reinterpret_cast<Fn6>(org_get_hw_revision)(maj, min, rev, d, e, f);
}

// HWLibs only implements PSP 3.1 and 11.0. Rembrandt's MP0 is 13.x; present it as Navi 23's
// 11.0.11 so the PSP 11 code paths get selected (the differing parts get routed separately).
static mach_vm_address_t org_psp_asic_type_init;
static uint64_t wrap_psp_asic_type_init(uint64_t psp, uint64_t info, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto ip = reinterpret_cast<uint32_t *>(info);
	LOG("psp_asic_type_init: MP0 %u.%u.%u", ip[2], ip[3], ip[4]);
	gSawPspMajor = ip[2];
	uint8_t copy[0x260];
	if (ip[2] == 13) {
		memcpy(copy, ip, sizeof(copy));
		auto cp = reinterpret_cast<uint32_t *>(copy);
		cp[2] = 11, cp[3] = 0, cp[4] = 11;
		info = reinterpret_cast<uint64_t>(copy);
		LOG("psp_asic_type_init: presenting MP0 as 11.0.11");
	}
	auto r = reinterpret_cast<Fn6>(org_psp_asic_type_init)(psp, info, c, d, e, f);
	LOG("psp_asic_type_init = %llx, psp type %u", r & 0xFFFFFFFF, *reinterpret_cast<uint32_t *>(psp + 0x7d94));
	gSawPspInit = r & 0xFFFFFFFF;
	return r;
}

// HWLibs has GC tables for 10.3.0 (Navi 21) and 10.3.4 (Navi 23) only. Rembrandt's GC is 10.3.3
// and Mendocino's 10.3.7, the same gfx10.3 design (Linux drives all with gfx_v10_0); present them as 10.3.4. Firmware and
// golden settings that differ are substituted separately.
static mach_vm_address_t org_gc_get_hw_version;
static uint64_t wrap_gc_get_hw_version(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto v = reinterpret_cast<Fn6>(org_gc_get_hw_version)(a, b, c, d, e, f) & 0xFFFFFFFF;
	gSawGcVersion = static_cast<uint32_t>(v);
	static bool logged;
	if (!logged) {
		logged = true;
		LOG("gc_get_hw_version: GC %llx%s", v, v == 0xa0303 || v == 0xa0307 ? ", presenting as 10.3.4" : "");
	}
	return v == 0xa0303 || v == 0xa0307 ? 0xa0304 : v;  // 680M = 10.3.3, 610M = 10.3.7
}

// PSP mailbox dump around KM ring creation (MP0 seg0 0x16000; C2PMSG_n = 0x40 + n).
static void dumpPspMailbox(const char *when) {
	constexpr uint32_t mp0 = 0x16000;
	LOG("psp %s: C2PMSG_35 %08x 64 %08x 69 %08x 70 %08x 71 %08x 81 %08x", when,
		mmioRead(mp0 + 0x63), mmioRead(mp0 + 0x80), mmioRead(mp0 + 0x85), mmioRead(mp0 + 0x86),
		mmioRead(mp0 + 0x87), mmioRead(mp0 + 0x91));
}

// The host's amdgpu (or an earlier VM run) leaves a KM ring / error status behind in the PSP,
// which keeps running across VM restarts. Destroy rings first, as Linux psp_v13_0_ring_stop does.
static void pspDestroyRings() {
	constexpr uint32_t c2pmsg64 = 0x16000 + 0x80;
	mmioWrite(c2pmsg64, 0x00030000);  // GFX_CTRL_CMD_ID_DESTROY_RINGS
	IODelay(20000);
	for (int i = 0; i < 2000 && !(mmioRead(c2pmsg64) & 0x80000000); i++)
		IODelay(1000);
	LOG("psp: destroy rings -> C2PMSG_64 %08x", mmioRead(c2pmsg64));
}

static void s3Sample(const char *when);  // stage 3 measurement, defined below

static mach_vm_address_t org_psp_ring_create;
static uint64_t wrap_psp_ring_create(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	dumpPspMailbox("before ring create");
	// The command processor goes busy somewhere between "before hw init" (GRBM 3028) and the TOC
	// (GRBM a0003028); the ring teardown and creation are in that window. Sample around each.
	if (b == 2)
		s3Sample("before gart census");
	if (b == 2)
		gartCensus("before KM ring create");
	// Only before the KM ring (type 2), which HWLibs creates first: DESTROY_RINGS tears down every
	// ring, including the KM ring HWLibs created moments ago when it later creates the UM ring (type 1).
	// Every time, not once per boot: the PSP keeps its rings across guest S3 + host S3, and the wake
	// powerUp's KM ring create fails against the stale one.
	if (b == 2) {
		s3Sample("before destroy rings");
		pspDestroyRings();
		s3Sample("after destroy rings");
	}
	auto r = reinterpret_cast<Fn6>(org_psp_ring_create)(a, b, c, d, e, f);
	if (b == 2)
		s3Sample("after KM ring create");
	dumpPspMailbox("after ring create");
	LOG("psp_ring_create(type %llu) = %llx", b, r & 0xFFFFFFFF);
	return r;
}

// PowerPlay event chains: same loop as PEM_ExcuteEventChain, but logging each task (as an offset
// from HWLibs' __TEXT; resolve offline with +0xc305000 against build/amd/AMDRadeonX6000HWLibs).
static mach_vm_address_t gHWLibsBase;
using PemTask = uint32_t (*)(void *, void *);
// Tasks that need driver-built power states from a dGPU PowerPlay table, which Rembrandt doesn't
// have (its PMFW manages DPM itself). Treated as succeeded.
static mach_vm_address_t gSkipTasks[1];
// Tasks whose failure is ignored. NotifyHWOfPowerSource (AC/DC to the SMU) fails on some guest S3
// wakes (TTL dispatcher not up yet, e.g. after WindowServer missed the sleep ack) and Apple then
// panics "Failed Power Play Resume"; Rembrandt's PMFW doesn't need it. `-rmbpwrsrc` = fatal again.
static mach_vm_address_t gTolerateTasks[1];
static uint64_t wrap_PEM_ExcuteEventChain(uint64_t ctx, uint64_t chain, uint64_t data, uint64_t, uint64_t, uint64_t) {
	if (!chain || !data)
		return 7;
	auto name = *reinterpret_cast<const char **>(chain + 0x8);
	auto lists = *reinterpret_cast<PemTask ***>(chain + 0x10);
	uint32_t res = 1;
	// Runtime chains (not boot/sleep) preceded both SDMA hangs that took the host down (1024-1238,
	// 1024-1332) and never returned: trace each task so the last line names the stuck one.
	bool trace = name && strcmp(name, "Initialize") && strcmp(name, "Complete Init") && strcmp(name, "Suspend") &&
	             strcmp(name, "Resume");
	if (trace)
		LOG("pem <%s>: start", name);
	for (; lists && *lists && res == 1; lists++) {
		for (auto task = *lists; *task; task++) {
			bool skip = false;
			for (auto t : gSkipTasks)
				skip |= t && t == reinterpret_cast<mach_vm_address_t>(*task);
			uint64_t t0 = 0;
			if (trace) {
				LOG("pem <%s>: task +%llx", name, reinterpret_cast<mach_vm_address_t>(*task) - gHWLibsBase);
				t0 = mach_absolute_time();
			}
			auto r = skip ? 1 : (*task)(reinterpret_cast<void *>(ctx), reinterpret_cast<void *>(data));
			if (trace) {
				uint64_t ns;
				absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
				if (ns > 50000000)
					LOG("pem <%s>: task +%llx took %llu ms", name, reinterpret_cast<mach_vm_address_t>(*task) - gHWLibsBase, ns / 1000000);
			}
			if (r != 1)
				LOG("pem <%s>: task +%llx = %u", name ? name : "?", reinterpret_cast<mach_vm_address_t>(*task) - gHWLibsBase, r);
			bool tolerate = false;
			for (auto t : gTolerateTasks)
				tolerate |= t && t == reinterpret_cast<mach_vm_address_t>(*task);
			if (r != 1 && tolerate) {
				LOG("pem <%s>: ignoring failed task", name ? name : "?");
				r = 1;
			}
			if (res == 1)
				res = r;
		}
	}
	LOG("pem <%s> = %u", name ? name : "?", res);
	return res;
}

// The GART/VMID0 page tables live in the UMA carve-out. Their PDEs/PTEs and the page-table base
// register need the carve-out's system physical address: VRAM offset + (GCMC_VM_FB_OFFSET << 24),
// as Linux's amdgpu_gmc_vram_mc2pa does. HWLibs' vm_10_1 does this only when the device caps mark
// the ASIC as UMA (vm ctx +0xc, bits 0x18), and the Navi 23 capability row we use says dGPU.
// Stage 3 measurement (patch 0016), read-only: one line with the command processor, RLC and GC
// memory state at a named point. Names and offsets from Linux v6.12 gc_10_3_0_offset.h.
static void s3Sample(const char *when) {
	if (rmbStage() != 3 || !mmioAvailable())
		return;
	constexpr uint32_t G0 = 0x1260, G1 = 0xA000;
	LOG("s3 %s: GRBM %x STATUS2 %x CP_STAT %x CPC %x CPF %x RLC_CNTL %x RLC_STAT %x BOOTLOAD %x", when,
	    mmioRead(G0 + 0x0da4), mmioRead(G0 + 0x0da2), mmioRead(G0 + 0x0f40), mmioRead(G0 + 0x0e24),
	    mmioRead(G0 + 0x0e27), mmioRead(G1 + 0x4c00), mmioRead(G1 + 0x4c04), mmioRead(G1 + 0x4e8d));
	LOG("s3 %s: FB %x-%x off %x SYSAP %x-%x ctx0 cntl %x pt %x_%08x start %x_%08x end %x_%08x fault %x addr %x_%08x", when,
	    mmioRead(G0 + 0x16fc), mmioRead(G0 + 0x16fd), mmioRead(G0 + 0x16e7), mmioRead(G0 + 0x1701),
	    mmioRead(G0 + 0x1702), mmioRead(G0 + 0x15fc), mmioRead(G0 + 0x1668), mmioRead(G0 + 0x1667),
	    mmioRead(G0 + 0x1688), mmioRead(G0 + 0x1687), mmioRead(G0 + 0x16a8), mmioRead(G0 + 0x16a7),
	    mmioRead(G0 + 0x15c8), mmioRead(G0 + 0x15ca), mmioRead(G0 + 0x15c9));
	// Address translation (UTCL2 / GCVM L2) and shader-array harvest state (patch 0021).
	LOG("s3 %s: UTCL2_HARVEST_BYPASS yc(16f8) %x CC_SA_DIS %x USER_SA_DIS %x L2_CNTL %x %x %x %x L2_STATUS %x L1_TLB %x FAULT_CNTL %x GB_ADDR %x CC_SH_ARRAY %x USER_SH_ARRAY %x RLC_SAFE %x",
	    when, mmioRead(G0 + 0x16f8), mmioRead(G0 + 0x0fe9), mmioRead(G0 + 0x0fea),
	    mmioRead(G0 + 0x15bc), mmioRead(G0 + 0x15bd), mmioRead(G0 + 0x15be), mmioRead(G0 + 0x15d4),
	    mmioRead(G0 + 0x15bf), mmioRead(G0 + 0x1703), mmioRead(G0 + 0x15c4), mmioRead(G0 + 0x13de),
	    mmioRead(G0 + 0x100f), mmioRead(G0 + 0x1010), mmioRead(G1 + 0x4ca0));
	// Patch 0022, read-only: where the command processor is stalled, which DMA it holds and to
	// which address, and the system aperture (Linux gfxhub_v2_1_init_system_aperture_regs).
	// GCVM_INVALIDATE_ENG*_SEM (0x160d) is NOT read: reading it takes the semaphore.
	LOG("s3 %s: CP_STALLED 1 %x 2 %x 3 %x CP_BUSY %x CPF_STALLED %x CPF_BUSY %x CPC_STALLED %x CPC_BUSY %x; DMA_ME ctl %x src %x_%08x dst %x_%08x cmd %x; DMA_PFP ctl %x src %x_%08x dst %x_%08x cmd %x; DMA_CNTL %x TAGS %x",
	    when, mmioRead(G0 + 0x0f3d), mmioRead(G0 + 0x0f3e), mmioRead(G0 + 0x0f3c), mmioRead(G0 + 0x0f3f),
	    mmioRead(G0 + 0x0e29), mmioRead(G0 + 0x0e28), mmioRead(G0 + 0x0e26), mmioRead(G0 + 0x0e25),
	    mmioRead(G1 + 0x2078), mmioRead(G1 + 0x2081), mmioRead(G1 + 0x2080), mmioRead(G1 + 0x2083),
	    mmioRead(G1 + 0x2082), mmioRead(G1 + 0x2084), mmioRead(G1 + 0x2077), mmioRead(G1 + 0x2086),
	    mmioRead(G1 + 0x2085), mmioRead(G1 + 0x2088), mmioRead(G1 + 0x2087), mmioRead(G1 + 0x2089),
	    mmioRead(G1 + 0x208a), mmioRead(G1 + 0x208b));
	LOG("s3 %s: AGP bot %x top %x base %x SYSAP_DEFAULT %x_%08x FAULT_CNTL2 %x INVALIDATE_ENG0 req %x ack %x", when,
	    mmioRead(G0 + 0x16ff), mmioRead(G0 + 0x16fe), mmioRead(G0 + 0x1700), mmioRead(G0 + 0x16e9),
	    mmioRead(G0 + 0x16e8), mmioRead(G0 + 0x15c5), mmioRead(G0 + 0x161f), mmioRead(G0 + 0x1631));
}

static mach_vm_address_t org_get_uma_physical_fb_offset;
static uint64_t wrap_get_uma_physical_fb_offset(uint64_t vm, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	s3Sample("before get_uma");
	if (rmbStage() == 3)
		LOG("s3 vm flags before get_uma: +0xc=%x +0x210=%llx", *reinterpret_cast<uint8_t *>(vm + 0xc),
		    *reinterpret_cast<uint64_t *>(vm + 0x210));
	*reinterpret_cast<uint8_t *>(vm + 0xc) |= 0x8;
	auto r = reinterpret_cast<Fn6>(org_get_uma_physical_fb_offset)(vm, b, c, d, e, f);
	LOG("vm: UMA physical FB offset %llx", *reinterpret_cast<uint64_t *>(vm + 0x210));
	s3Sample("after get_uma");
	return r;
}

// Stage 3 measurement (patch 0016): every HWLibs wait goes through AmdTtlServices::cosWaitForFunc
// (cos_wait_for_input: +0 callback, +8 context, +0x10 timeout in ms). Apple's own timeout message
// prints the callback as <ptr>; print it as an offset from the HWLibs load address instead, so the
// function that waits has a name. Only waits of 20 ms or more are logged.
static mach_vm_address_t org_cosWaitForFunc;
static uint64_t wrap_cosWaitForFunc(uint64_t self, uint64_t in, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	uint64_t cb = in ? *reinterpret_cast<const uint64_t *>(in) : 0;
	uint32_t tmo = in ? *reinterpret_cast<const uint32_t *>(in + 0x10) : 0;
	// The caller is the per-IP wrapper (_gvm_cos_wait_for, _psp_cos_wait_for, ...): it says which IP waits.
	uint64_t caller = reinterpret_cast<uint64_t>(__builtin_return_address(0));
	uint64_t t0 = mach_absolute_time(), ns;
	auto r = reinterpret_cast<Fn6>(org_cosWaitForFunc)(self, in, c, d, e, f);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	if (ns >= 20000000) {
		LOG("s3 wait: callback +%llx caller +%llx timeout %u ms took %llu ms ret %llx", cb ? cb - gHWLibsBase : 0,
		    caller - gHWLibsBase, tmo, ns / 1000000, r & 0xFFFFFFFF);
		s3Sample("after long wait");
	}
	return r;
}

// Stage 3 measurement (patch 0016): the GC and GVM step/event index handed to the Apple logger
// (index into _gc_log_event_map / _gvm_log_event_map). Index 7 of the GC map is the normal
// "firmware list built" mark (0xc00c0401).
static mach_vm_address_t org_gc_cos_write_amdlog, org_gvm_cos_write_amdlog;
static uint64_t wrap_gc_cos_write_amdlog(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	LOG("s3 gc amdlog: index %#llx", b & 0xFFFFFFFF);
	return reinterpret_cast<Fn6>(org_gc_cos_write_amdlog)(a, b, c, d, e, f);
}
static uint64_t wrap_gvm_cos_write_amdlog(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	LOG("s3 gvm amdlog: index %#llx", b & 0xFFFFFFFF);
	return reinterpret_cast<Fn6>(org_gvm_cos_write_amdlog)(a, b, c, d, e, f);
}

// Clamps a power state's clocks to the PowerPlay table's limits and divides by them; with no
// pptable on Rembrandt they are all zero (divide error). PMFW owns DPM, so leave states as-is.
static uint64_t wrap_ApplyClocksAdjustRules(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	return 1;  // PP_Result_OK
}

// bgm hw init applies the device-capability golden table (Navi23's: GL2 match masks 0xffffffcf etc.)
// and vm_10_3_hw_init programs more GC registers; after each, put Rembrandt's golden values back.
static mach_vm_address_t org_execute_register_golden_settings, org_gc_10_3_initialize_registers, org_gc_check_ucode_loaded_10_1;
static uint64_t wrap_gc_check_ucode_loaded_10_1(uint64_t gc, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto g = reinterpret_cast<const uint8_t *>(gc);
	uint32_t regStat = g ? *reinterpret_cast<const uint32_t *>(g + 0xb38) : 0;
	uint32_t regBoot = g ? *reinterpret_cast<const uint32_t *>(g + 0xb3c) : 0;
	uint32_t f322 = g ? g[0x322] : 0, f326 = g ? g[0x326] : 0, f329 = g ? g[0x329] : 0;
	LOG("gc_check_ucode_loaded: enter flags 322=%u 326=%u 329=%u regStat=%x regBoot=%x; RLC_CNTL=%x RLC_STAT=%x BOOTLOAD=%x CP_STAT=%x GRBM=%x",
	    f322, f326, f329, regStat, regBoot,
	    mmioRead(0xA000 + 0x4c00), mmioRead(0xA000 + 0x4c04), mmioRead(0xA000 + 0x4e8d),
	    mmioRead(0x1260 + 0x0f40), mmioRead(0x1260 + 0x0da4));
	auto r = reinterpret_cast<Fn6>(org_gc_check_ucode_loaded_10_1)(gc, b, c, d, e, f);
	uint32_t rlcCntl = mmioRead(0xA000 + 0x4c00), rlcStat = mmioRead(0xA000 + 0x4c04);
	uint32_t bootload = mmioRead(0xA000 + 0x4e8d), cpStat = mmioRead(0x1260 + 0x0f40);
	uint32_t grbm = mmioRead(0x1260 + 0x0da4);
	LOG("gc_check_ucode_loaded: exit r=%llx; RLC_CNTL=%x RLC_STAT=%x BOOTLOAD=%x CP_STAT=%x GRBM=%x",
	    r & 0xFFFFFFFF, rlcCntl, rlcStat, bootload, cpStat, grbm);
	// Forced accept of a running RLC (patch 0015). OFF by default since patch 0016: it hid the real
	// failure. Linux v6.12 keeps psp->autoload_supported = true for MP0 13.0.8 (amdgpu_psp.c:167,
	// 218-225) and gfx_v10_0_wait_for_rlc_autoload_complete needs CP_STAT == 0 and BOOTLOAD_COMPLETE
	// (bit 31). RLC_STAT 0x25 is RLC_BUSY | GPM_BUSY | THREAD_0_BUSY, not "loaded", and the boots show
	// gc+0x329 = 0. With the accept on, the next step (enter_rlc_safe_mode) times out instead
	// (event 0xc0100211). -rmbacceptrlc turns it back on for comparison only.
	if ((r & 0xFFFFFFFF) != 0 && gcHwVersion() == 0xa0307 && (rlcCntl & 1) && rlcStat == 0x25 &&
	    checkKernelArgument("-rmbacceptrlc")) {
		LOG("gc_check_ucode_loaded: Mendocino PSP front-door load, RLC running (RLC_CNTL=%x RLC_STAT=%x) -> returning 0",
		    rlcCntl, rlcStat);
		return 0;
	}
	if ((r & 0xFFFFFFFF) != 0) {
		// Late completion: Apple waited 50 ms. Keep looking for up to 400 ms more, with the condition
		// Linux uses (gfx_v10_0_wait_for_rlc_autoload_complete): CP_STAT == 0 AND BOOTLOAD_COMPLETE.
		// Sleeps instead of busy-waiting, and logs when each of the two conditions first holds.
		auto done = [&]() { return cpStat == 0 && (bootload & 0x80000000u) != 0 && bootload != 0xFFFFFFFFu; };
		int cpIdleAt = cpStat == 0 ? 0 : -1, bootAt = (bootload & 0x80000000u) && bootload != 0xFFFFFFFFu ? 0 : -1;
		for (int ms = 10; ms <= 400 && !done(); ms += 10) {
			IOSleep(10);
			bootload = mmioRead(0xA000 + 0x4e8d);
			rlcStat = mmioRead(0xA000 + 0x4c04);
			cpStat = mmioRead(0x1260 + 0x0f40);
			if (cpIdleAt < 0 && cpStat == 0)
				cpIdleAt = ms;
			if (bootAt < 0 && (bootload & 0x80000000u) && bootload != 0xFFFFFFFFu)
				bootAt = ms;
		}
		LOG("gc_check_ucode_loaded: late wait: CP_STAT==0 first at %d ms, BOOTLOAD_COMPLETE first at %d ms (-1 = never)",
		    cpIdleAt, bootAt);
		if (done()) {
			LOG("gc_check_ucode_loaded: autoload complete late (bootload=%x rlc_stat=%x cp_stat=0) -> returning 0",
			    bootload, rlcStat);
			return 0;
		}
		LOG("gc_check_ucode_loaded: diag +400ms: BOOTLOAD=%x RLC_STAT=%x RLC_GPM_STAT=%x RLC_SRM_STAT=%x SCHED=%x GRBM2=%x CPC=%x CPF=%x MEC_CNTL=%x ME_CNTL=%x MEC1_IP=%x",
		    bootload, rlcStat, mmioRead(0xA000 + 0x4e6e), mmioRead(0xA000 + 0x4c9b), mmioRead(0xA000 + 0x4ca1),
		    mmioRead(0x1260 + 0x0da2), mmioRead(0x1260 + 0x0e24), mmioRead(0x1260 + 0x0e27),
		    mmioRead(0x1260 + 0x0f55), mmioRead(0x1260 + 0x0f56), mmioRead(0x1260 + 0x0f48));
		LOG("gc_check_ucode_loaded: gcvm: FB=%x-%x off=%x ctx0=%x fault=%x addr=%x_%08x; psp 64=%08x 81=%08x",
		    mmioRead(0x1260 + 0x16fc), mmioRead(0x1260 + 0x16fd), mmioRead(0x1260 + 0x16e7),
		    mmioRead(0x1260 + 0x15fc), mmioRead(0x1260 + 0x15c8), mmioRead(0x1260 + 0x15ca), mmioRead(0x1260 + 0x15c9),
		    mmioRead(0x16000 + 0x80), mmioRead(0x16000 + 0x91));
	}
	return r;
}
static uint64_t wrap_execute_register_golden_settings(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(org_execute_register_golden_settings)(a, b, c, d, e, f);
	LOG("golden: after execute_register_golden_settings (%llx)", r);
	applyGcGolden();
	return r;
}
static uint64_t wrap_gc_10_3_initialize_registers(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(org_gc_10_3_initialize_registers)(a, b, c, d, e, f);
	LOG("golden: after gc_10_3_initialize_registers (%llx)", r);
	applyGcGolden();
	return r;
}

// Stage 2 (rmbstage=2): the hardware-init entry points fail before any of Apple's code runs.
// Watch the two return conventions: _ttl_hw_init returns bool to _ttl_initialize (0 = false =
// failure, causing ttl_initialize to fail cleanly with 4; returning 1 would claim success!), while
// _psp_hw_init returns a C SWIP status code (0 = OK, nonzero = failure).
static uint64_t block_ttl_hw_init(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	LOG("stage 2: ttl_hw_init BLOCKED, returning 0 (false) without running Apple's code");
	return 0;
}
static uint64_t block_psp_hw_init(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	LOG("stage 2: psp_hw_init BLOCKED, returning 1 (error) without running Apple's code");
	return 1;
}

// Hooks that only matter once hardware init runs; stage 2 does not install them. Stage 3 leaves out
// only the last two (the wake-time VBIOS POST: no sleep support at that stage).
static bool stage2Skips(const char *symbol, bool s3) {
	static const char *const skip[] {"_execute_register_golden_settings", "_gc_10_3_initialize_registers",
		"_psp_ring_create", "_psp_power_up_event", "_vbs_hw_init"};
	for (size_t i = s3 ? 3 : 0; i < arrsize(skip); i++)
		if (!strcmp(symbol, skip[i]))
			return true;
	return false;
}

// Stage 3 (rmbstage=3): hardware init runs only if everything stage 2 was meant to establish holds at
// THIS boot. Each line is an assumption M3 inherits from M2; one FAIL and ttl_hw_init is blocked
// exactly as at stage 2, with nothing written. Numbers: Linux soc15_hw_ip.h hardware ids (GC 11,
// MP0 255, MP1 1, SDMA0 42); bases as in this file, smu.cpp, golden.cpp and probe.cpp.
static bool gStage3Armed;
bool rmbStage3Armed() { return gStage3Armed; }
static bool pciIdentitySeen();  // below, next to the IOPCIFamily hooks

static bool stage3Preflight() {
	const struct { const char *what; bool ok; } checks[] {
		{"PCI identity hook saw 1002:1506", pciIdentitySeen()},
		{"register aperture mapped (BAR 5 is 512 KB)", mmioAvailable()},
		{"capability row found (ttlSetDeviceCapabilityEntry = 1)", gSawCapEntry == 1},
		{"PSP type set (MP0 major 13, psp_asic_type_init = 0)", gSawPspMajor == 13 && gSawPspInit == 0},
		{"HWLibs parsed GC 10.3.7 -> 10.3.3 -> 10.3.4", gcHwVersion() == 0xa0307 && (gSawGcVersion == 0xa0303 || gSawGcVersion == 0xa0307)},
		{"PMFW answered GetSmuVersion", smuPmfwOk()},
		{"discovery table: GC 10.3.7, bases 0x1260 / 0xA000", ipDiscIs(11, 10, 3, 7, 0x1260, 0xA000)},
		{"discovery table: MP0 13.0.8, base 0x16000", ipDiscIs(255, 13, 0, 8, 0x16000, ~0u)},
		{"discovery table: MP1 13.0.8, base 0x16000", ipDiscIs(1, 13, 0, 8, 0x16000, ~0u)},
		{"discovery table: SDMA0 5.2.7, base 0x1260", ipDiscIs(42, 5, 2, 7, 0x1260, ~0u)},
		{"firmware: mendocino set, 11 GC + 1 SDMA descriptors and the PSP hooks in place", firmwareReady("mendocino")},
		{"framebuffer: headless, 6 write-dropping register hooks", gFbStagedOk},
	};
	bool all = true;
	for (auto &c : checks) {
		LOG("stage 3 preflight: %s: %s", c.what, c.ok ? "ok" : "FAIL");
		all = all && c.ok;
	}
	return all;
}

static mach_vm_address_t org_ttl_hw_init_s3, org_psp_hw_init_s3;
static uint64_t stage3_ttl_hw_init(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	thermalBeginTransition(true);
	if (!stage3Preflight()) {
		thermalEndTransition(ThermalTransition::Init);
		LOG("stage 3: ttl_hw_init BLOCKED by the preflight, returning 0 (false) without running Apple's code");
		return 0;
	}
	gStage3Armed = true;
	LOG("stage 3: preflight passed, hardware init allowed");
	LOG("stage 3: kext patch 0041, built " __DATE__ " " __TIME__ "; forced RLC accept %s; asd %s; cam check %s; gart clean %s; utcl2 harvest %s; framebuffers %s; accelerator message 6 %s",
	    checkKernelArgument("-rmbacceptrlc") ? "ON (-rmbacceptrlc)" : "off",
	    checkKernelArgument("-rmbsendasd") ? "sent (-rmbsendasd)" : "not sent",
	    checkKernelArgument("-rmbcamcheck") ? "Apple's (-rmbcamcheck)" : "skipped",
	    checkKernelArgument("-rmbgpuclean") ? "by GPU DMA (-rmbgpuclean)" : "by CPU",
	    checkKernelArgument("-rmbutcl2harvest") ? "programmed (-rmbutcl2harvest)" : "not programmed",
	    checkKernelArgument("-rmbfbstubs") ? "stubs kept, enableController refused (-rmbfbstubs, 4a)" : "none (headless)",
	    !checkKernelArgument("-rmbfbstubs") ? "not sent (no framebuffers)" : checkKernelArgument("-rmbnomsg6") ? "not sent (-rmbnomsg6)" : checkKernelArgument("-rmbirqauto") ? "sent at the first enableController; interrupts and message 0x1b during boot, in Apple's order (-rmbirqauto)"
	                                        : "sent at the first enableController; interrupts on NVRAM rmb-irq, message 0x1b on NVRAM rmb-msg1b");
	smuStage3BeforeHwInit();
	s3Sample("before ttl_hw_init");
	LOG(">> ttl_hw_init(%llx, %llx)", a, b);
	auto r = reinterpret_cast<Fn6>(org_ttl_hw_init_s3)(a, b, c, d, e, f);
	LOG("<< ttl_hw_init = %llx (bool: %u)", r, static_cast<unsigned>(r & 0xFF));
	s3Sample("after ttl_hw_init");
	if ((r & 0xFF) && rmbStage3Armed())
		thermalStart();
	thermalEndTransition(ThermalTransition::Init);
	return r;
}

// -rmbpsponly: let Apple's psp_hw_init run (rings, TMR, firmware load), then report failure so
// ttl_hw_init stops before the GC is brought up, and go back to stage 2's write rules.
static uint64_t stage3_psp_hw_init(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	if (!gStage3Armed) {
		LOG("stage 3: psp_hw_init BLOCKED (the preflight has not passed), returning 1 without running Apple's code");
		return 1;
	}
	s3Sample("before psp_hw_init");
	LOG(">> psp_hw_init(%llx, %llx)", a, b);
	auto r = reinterpret_cast<Fn6>(org_psp_hw_init_s3)(a, b, c, d, e, f);
	LOG("<< psp_hw_init = %llx", r);
	s3Sample("after psp_hw_init");
	if (!checkKernelArgument("-rmbpsponly"))
		return r;
	gStage3Armed = false;
	LOG("stage 3: -rmbpsponly: stopping after psp_hw_init, reporting failure to its caller, writes blocked again");
	return (r & 0xFFFFFFFF) ? r : 1;
}

// 610M fixes that follow what Linux v6.12 does for GC 10.3.7 / MP0 13.0.8 (patch 0017).
// Each has a boot-arg that restores Apple's Navi 23 behaviour.

// (a) _psp_asd_load sends the Navi 23 ASD embedded in HWLibs (_psp_asd_bin, command 0x4). The
// 13.0.8 TOS refuses it in every stage 3 boot (event 0x140402, tag 0x7), and HWLibs carries on as
// if it had loaded. Do not send an image the TOS refuses: report success without sending, which is
// also what _psp_asd_load itself does when psp+0x28 has bits 0x6 set. (Whether Linux ships an ASD
// for 13.0.8 inside psp_13_0_8_ta.bin has not been checked: that file is not on this machine.)
// With no ASD session, _psp_asd_unload must not send its unload either (Linux psp_asd_terminate
// returns early when the ASD was never initialised). -rmbsendasd: send and unload as Apple does.
static bool gAsdSkipped;
static mach_vm_address_t org_psp_asd_load, org_psp_asd_unload;
static uint64_t wrap_psp_asd_load(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	if (gcHwVersion() == 0xa0307 && !checkKernelArgument("-rmbsendasd")) {
		gAsdSkipped = true;
		LOG("psp: 610M: Navi 23 ASD not sent (the 13.0.8 TOS refuses it), returning 0");
		return 0;
	}
	auto r = reinterpret_cast<Fn6>(org_psp_asd_load)(a, b, c, d, e, f);
	LOG("psp: asd_load = %llx", r & 0xFFFFFFFF);
	return r;
}
static uint64_t wrap_psp_asd_unload(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	if (gAsdSkipped) {
		LOG("psp: 610M: ASD unload not sent (no ASD session), returning 0");
		return 0;
	}
	auto r = reinterpret_cast<Fn6>(org_psp_asd_unload)(a, b, c, d, e, f);
	LOG("psp: asd_unload = %llx", r & 0xFFFFFFFF);
	return r;
}

// (b) _gc_check_grbm_cam_remap_10_3 writes a test pattern and, when it does not read back, the
// Navi 23 path programs GRBM_CAM_INDEX/DATA. On this APU that access is refused (RSMU security
// violation at 0x3e810 = GRBM_CAM_INDEX). Linux gfx_v10_0_check_grbm_cam_remapping returns true
// for 10.3.1/3/6/7 without touching anything. Do the same. -rmbcamcheck: run Apple's check.
static mach_vm_address_t org_gc_check_grbm_cam_remap_10_3;
static uint64_t wrap_gc_check_grbm_cam_remap_10_3(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	if (gcHwVersion() == 0xa0307 && !checkKernelArgument("-rmbcamcheck")) {
		LOG("gc: 610M: GRBM CAM remap check skipped, returning 1 (remapped), as Linux does for GC 10.3.7");
		return 1;
	}
	auto r = reinterpret_cast<Fn6>(org_gc_check_grbm_cam_remap_10_3)(a, b, c, d, e, f);
	LOG("gc: check_grbm_cam_remap = %llx", r & 0xFF);
	return r;
}

// (c) _gc_hw_init_internal calls _gc_golden_settings_execution directly, after the ucode check;
// it writes the Navi 23 table (GL2A/GL2C_ADDR_MATCH_MASK 0xffffffcf). Put the GC 10.3.7 values
// back right after it, on the same thread, instead of leaving it to the guard thread.
static mach_vm_address_t org_gc_golden_settings_execution;
static uint64_t wrap_gc_golden_settings_execution(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(org_gc_golden_settings_execution)(a, b, c, d, e, f);
	LOG("golden: after gc_golden_settings_execution");  // the function sets no return value
	applyGcGolden();
	return r;
}

// (d) patch 0020. _vm_10_1_init_gart_pt runs _vm_10_1_create_primary_page_table, which calls
// _vm_clean_primary_page_table to zero the new GART table, and only afterwards programs the GART
// registers and enables context 0. The clean zeroes the first chunk with the CPU and fills the
// rest by doubling it with the command processor's DMA engine (_gvm_cgs_gpu_memory_copy ->
// _vm_10_1_cp_dma_copy), unless [gvm]+0xe70 == 1, in which case it zeroes everything with the CPU.
// Measured on the 610M (boot of 24/11 18:26): with context 0 still off (GCVM_CONTEXT0_CNTL 7ffe80,
// page table base 0) that DMA never ends. CP_STAT goes from 0 to 80404000 (CP_BUSY | DMA_BUSY |
// UTCL2IU_BUSY), the 50 ms wait on _gc_10_1_is_cp_dma_idle times out, HWLibs falls back to the CPU
// clear by itself, and the command processor stays busy for good, so the RLC autoload can never
// complete (Linux needs CP_STAT == 0). Linux v6.12 never uses CP DMA here: it writes the GART table
// with the CPU (amdgpu_gmc_set_pte_pde). This memory is CPU-visible on UMA, so take HWLibs' own CPU
// path from the start: hold [gvm]+0xe70 at 1 for the duration of the clean only, then restore it.
// -rmbgpuclean: leave Apple's DMA fill.
static mach_vm_address_t org_vm_clean_primary_page_table;
static uint64_t wrap_vm_clean_primary_page_table(uint64_t vm, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	uint64_t gvm = vm ? *reinterpret_cast<const uint64_t *>(vm) : 0;
	// Only while GC VM context 0 is still off (GCVM_CONTEXT0_CNTL bit 0 clear): that is the state
	// in which the DMA fill hangs. With the context on, Apple's path is left alone.
	uint32_t ctx0 = mmioAvailable() ? mmioRead(0x1260 + 0x15fc) : 1;
	if (!gvm || gcHwVersion() != 0xa0307 || (ctx0 & 1) || checkKernelArgument("-rmbgpuclean")) {
		LOG("s3 clean_pt: Apple's DMA fill left alone (ctx0 cntl %x)", ctx0);
		s3Sample("before clean_pt (Apple's DMA fill)");
		auto r = reinterpret_cast<Fn6>(org_vm_clean_primary_page_table)(vm, b, c, d, e, f);
		s3Sample("after clean_pt (Apple's DMA fill)");
		return r;
	}
	auto e70 = reinterpret_cast<uint32_t *>(gvm + 0xe70);
	uint32_t old = *e70;
	uint64_t mc = *reinterpret_cast<const uint64_t *>(vm + 0x168);
	uint64_t cpu = *reinterpret_cast<const uint64_t *>(vm + 0x178);
	uint64_t first = *reinterpret_cast<const uint32_t *>(vm + 0x148);
	uint64_t rest = *reinterpret_cast<const uint64_t *>(vm + 0x190) & 0xFFFFFFFFu;  // HWLibs uses 32 bits of it
	LOG("s3 clean_pt: [gvm]+0xe70 %u -> 1 for this call; ctx0 cntl %x; table cpu ptr %s (low %08x), mc %x_%08x, first %#llx + rest %#llx = %#llx bytes",
	    old, ctx0, cpu ? "set" : "NULL", static_cast<uint32_t>(cpu), static_cast<uint32_t>(mc >> 32),
	    static_cast<uint32_t>(mc), first, rest, first + rest);
	s3Sample("before clean_pt");
	*e70 = 1;
	auto r = reinterpret_cast<Fn6>(org_vm_clean_primary_page_table)(vm, b, c, d, e, f);
	*e70 = old;
	// The zeroes must have left the CPU before _vm_10_1_initialize_gart_registers turns context 0 on.
	// HWLibs only invalidates the HDP read cache here (_gvm_invalidate_flush {8, 2}); it does not flush
	// the CPU side. Linux does mb() after its CPU writes (amdgpu_gart.c). clflush is harmless on an
	// uncached or write-combining mapping and covers the cached case. Sanity bound: 16 MB.
	if (cpu && first + rest <= 0x1000000) {
		for (uint64_t p = cpu & ~63ull; p < cpu + first + rest; p += 64)
			asm volatile("clflush (%0)" : : "r"(p) : "memory");
		asm volatile("mfence" : : : "memory");
		LOG("s3 clean_pt: CPU cache flushed over %#llx bytes", first + rest);
	} else {
		LOG("s3 clean_pt: CPU cache flush skipped (cpu ptr %s, size %#llx)", cpu ? "set" : "NULL", first + rest);
	}
	s3Sample("after clean_pt");
	return r;
}

// (e) patch 0021. The kext presents GC 10.3.7 to HWLibs as 10.3.3, so HWLibs runs
// _vm_10_3_3_hw_init, whose last step is _gc_10_3_1_initialize_utcl2_bypass_groups: it reads the
// shader-array disable bits (CC_GC_SA_UNIT_DISABLE | GC_USER_SA_UNIT_DISABLE, bits 9:8), turns each
// disabled array into a pair of bits and writes GCUTCL2_HARVEST_BYPASS_GROUPS. That is Linux's
// gfxhub_v2_1_utcl2_harvest, which does it ONLY for GC 10.3.1 and 10.3.3 (gfxhub_v2_1.c:544-582);
// for 10.3.7 it programs nothing. Measured on the 610M (boot of 24/11 19:03, patch 0020): with the
// GART clean no longer using CP DMA the command processor stays idle through all 11 LOAD_IP_FW,
// and the moment AUTOLOAD_RLC runs CP_STAT becomes 80404000 with UTCL2IU_BUSY again: whatever goes
// through the UTCL2 never gets an answer. Do what Linux does for this chip: leave the bypass
// groups alone. -rmbutcl2harvest: let HWLibs program them as for the 680M.
static mach_vm_address_t org_gc_10_3_1_initialize_utcl2_bypass_groups;
static uint64_t wrap_gc_10_3_1_initialize_utcl2_bypass_groups(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	constexpr uint32_t G0 = 0x1260;
	bool can = mmioAvailable();
	uint32_t efuse = can ? mmioRead(G0 + 0x0fe9) : 0, user = can ? mmioRead(G0 + 0x0fea) : 0;
	uint32_t yc = can ? mmioRead(G0 + 0x16f8) : 0, gen = 0;  // 0x16fa is not readable on GC 10.3.7 (GRBM_READ_ERROR), patch 0029
	uint32_t dis = ((efuse | user) >> 8) & 3, want = (dis & 1 ? 3u : 0u) | (dis & 2 ? 0xcu : 0u);
	if (gcHwVersion() == 0xa0307 && !checkKernelArgument("-rmbutcl2harvest")) {
		// HWLibs writes the register even when the value is 0, so the skipped write is a no-op only
		// when it equals what 0x16f8 holds now. 0x16f8 is GCMC_VM_XGMI_LFB_SIZE in the 10.3.x
		// header; the harvest name comes from Linux's local YELLOW_CARP define. The same function
		// is also reached from _vm_10_3_3_event_notification (events 4, 6, 9): this line repeats.
		LOG("gc: 610M: UTCL2 harvest bypass groups NOT programmed (Linux does it only for GC 10.3.1/10.3.3); CC_SA_DIS %x USER_SA_DIS %x -> HWLibs would write %x to 0x16f8, which holds %x (%s); gen(16fa) %x",
		    efuse, user, want, yc, want == yc ? "same value: skipping changes nothing" : "DIFFERENT: skipping changes the chip state", gen);
		return 0;
	}
	auto r = reinterpret_cast<Fn6>(org_gc_10_3_1_initialize_utcl2_bypass_groups)(a, b, c, d, e, f);
	LOG("gc: utcl2 bypass groups programmed by HWLibs: CC_SA_DIS %x USER_SA_DIS %x (expected value %x); yc(16f8) %x -> %x, gen(16fa) %x -> %x",
	    efuse, user, want, yc, can ? mmioRead(G0 + 0x16f8) : 0, gen, 0u);
	return r;
}

static mach_vm_address_t orgThermalSetPower, orgThermalResetAdapter;

static uint64_t wrapThermalSetPower(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	const bool on = a && b && !*reinterpret_cast<const uint32_t *>(b);
	thermalBeginTransition(false);
	auto result = reinterpret_cast<Fn6>(orgThermalSetPower)(a, b, c, d, e, f);
	thermalEndTransition(on && static_cast<uint32_t>(result) == 0 ?
	                     ThermalTransition::PowerUp : ThermalTransition::PowerDown);
	return result;
}

static uint64_t wrapThermalResetAdapter(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	thermalBeginTransition(true);
	auto result = reinterpret_cast<Fn6>(orgThermalResetAdapter)(a, b, c, d, e, f);
	thermalEndTransition(ThermalTransition::Reset);
	return result;
}

static void processHWLibs(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	bool s2 = rmbStage() == 2, s3 = rmbStage() == 3;
	if (s3 && checkKernelArgument("-rmbthermalmmio")) {
		KernelPatcher::RouteRequest power("_TtlRtsSetPowerState", wrapThermalSetPower, orgThermalSetPower);
		KernelPatcher::RouteRequest reset("_TtlRtsResetAdapter", wrapThermalResetAdapter, orgThermalResetAdapter);
		const bool powerOk = patcher.routeMultiple(index, &power, 1, address, size);
		patcher.clearError();
		const bool resetOk = patcher.routeMultiple(index, &reset, 1, address, size);
		patcher.clearError();
		if (powerOk && resetOk)
			thermalHooksReady(ThermalTtlHooks);
		LOG("thermal: TTL power/reset guards %u/%u", powerOk, resetOk);
	}
	KernelPatcher::RouteRequest requests[] {
		{"_ttl_sw_init", wrap_ttl_sw_init, org_ttl_sw_init},
		{"_ttl_hw_init", s3 ? stage3_ttl_hw_init : s2 ? block_ttl_hw_init : wrap_ttl_hw_init, s3 ? org_ttl_hw_init_s3 : org_ttl_hw_init},
		{"_IpiSwInit", wrap_IpiSwInit, org_IpiSwInit},
		{"_IpiHwInit", wrap_IpiHwInit, org_IpiHwInit},
		{"_TlsSwInit", wrap_TlsSwInit, org_TlsSwInit},
		{"_TlsHwInit", wrap_TlsHwInit, org_TlsHwInit},
		{"_psp_sw_init", wrap_psp_sw_init, org_psp_sw_init},
		{"_PP_Initialize_internal", wrap_PP_Initialize_internal, org_PP_Initialize_internal},
		{"_PHM_Initialize", wrap_PHM_Initialize, org_PHM_Initialize},
		{"_PEM_Initialize", wrap_PEM_Initialize, org_PEM_Initialize},
		{"_PSM_Initialize", wrap_PSM_Initialize, org_PSM_Initialize},
		{"_PECI_Initialize", wrap_PECI_Initialize, org_PECI_Initialize},
		{"_PhwNavi21_Initialize", wrap_PhwNavi21_Initialize, org_PhwNavi21_Initialize},
		{"_PP_Tables_Initialize", wrap_PP_Tables_Initialize, org_PP_Tables_Initialize},
		{"_PP_ThermalController_Initialize", wrap_PP_ThermalController_Initialize, org_PP_ThermalController_Initialize},
		{"_PHM_RegAccessInitialize", wrap_PHM_RegAccessInitialize, org_PHM_RegAccessInitialize},
		{"_PP_Navi21_Thermal_Initialize", wrap_PP_Navi21_Thermal_Initialize, org_PP_Navi21_Thermal_Initialize},
		{"_psp_allocate_private_mem", wrap_psp_allocate_private_mem, org_psp_allocate_private_mem},
		{"_psp_ring_init", wrap_psp_ring_init, org_psp_ring_init},
		{"_psp_cmd_km_init", wrap_psp_cmd_km_init, org_psp_cmd_km_init},
		{"_psp_dtm_init", wrap_psp_dtm_init, org_psp_dtm_init},
		{"_psp_np_fw_init", wrap_psp_np_fw_init, org_psp_np_fw_init},
		{"_psp_ring_create", wrap_psp_ring_create, org_psp_ring_create},
		{"_psp_cmd_km_reset", wrap_psp_cmd_km_reset, org_psp_cmd_km_reset},
		{"_psp_tmr_load", wrap_psp_tmr_load, org_psp_tmr_load},
		{"_gc_sw_init", wrap_gc_sw_init, org_gc_sw_init},
		{"_gc_get_hw_version", wrap_gc_get_hw_version, org_gc_get_hw_version},  // after TRACE: GC 10.3.3 -> 10.3.4
		{"_gc_get_config", wrap_gc_get_config, org_gc_get_config},
		{"_execute_register_golden_settings", wrap_execute_register_golden_settings, org_execute_register_golden_settings},
		{"_gc_10_3_initialize_registers", wrap_gc_10_3_initialize_registers, org_gc_10_3_initialize_registers},
		{"_gc_check_ucode_loaded_10_1", wrap_gc_check_ucode_loaded_10_1, org_gc_check_ucode_loaded_10_1},
		{"_gc_set_fw_entry_info", wrap_gc_set_fw_entry_info, org_gc_set_fw_entry_info},
		{"_gc_init_fcn_ptr_list", wrap_gc_init_fcn_ptr_list, org_gc_init_fcn_ptr_list},
		{"_gc_validate_hw_config_tbl_version", wrap_gc_validate_hw_config_tbl_version, org_gc_validate_hw_config_tbl_version},
		{"_psp_hw_init", s3 ? stage3_psp_hw_init : s2 ? block_psp_hw_init : wrap_psp_hw_init, s3 ? org_psp_hw_init_s3 : org_psp_hw_init},
		{"_psp_init_pfn_ptr", wrap_psp_init_pfn_ptr, org_psp_init_pfn_ptr},
		{"_ttlDevCreateInstance", wrap_ttlDevCreateInstance, org_ttlDevCreateInstance},
		{"_ttl_cgs_initialize", wrap_ttl_cgs_initialize, org_ttl_cgs_initialize},
		{"_validateCosInfo", wrap_validateCosInfo, org_validateCosInfo},
		{"_bcs_log", wrap_bcs_log, org_bcs_log},
		{"_vbs_hw_init", wrap_vbs_hw_init, org_vbs_hw_init},
		{"_psp_power_up_event", wrap_psp_power_up_event, org_psp_power_up_event},
		{"_pcie_ip_sw_init", wrap_pcie_ip_sw_init},
		{"_parse_ip_discovery_v2_tbl", wrap_parse_ip_discovery_v2_tbl, org_parse_ip_discovery_v2_tbl},
		{"_PEM_ExcuteEventChain", wrap_PEM_ExcuteEventChain},
		{"_Phw_CommonDynamicState_ApplyClocksAdjustRules", wrap_ApplyClocksAdjustRules},
		{"_get_hw_revision", wrap_get_hw_revision, org_get_hw_revision},
		{"_psp_asic_type_init", wrap_psp_asic_type_init, org_psp_asic_type_init},
		{"_ttlSetDeviceCapabilityEntry", wrap_ttlSetDeviceCapabilityEntry, org_ttlSetDeviceCapabilityEntry},
		{"_vm_10_1_get_uma_physical_fb_offset", wrap_get_uma_physical_fb_offset, org_get_uma_physical_fb_offset},
		{"_ttl_initialize", wrap_ttl_initialize, org_ttl_initialize},
		{"__ZN14AmdTtlServices10initializeEP30_TtlLibraryInitializationInput", wrap_TtlInitialize, org_TtlInitialize},
		{"__ZN14AmdTtlServices10initializeEv", wrap_TtlServicesInitialize, org_TtlServicesInitialize},
		{"__ZN14AmdTtlServices13initializeCosEv", wrap_TtlInitializeCos, org_TtlInitializeCos},
		{"__ZN14AmdTtlServices13initializeGmmEv", wrap_TtlInitializeGmm, org_TtlInitializeGmm},
		{"__ZN14AmdTtlServices13initializeIcmEv", wrap_TtlInitializeIcm, org_TtlInitializeIcm},
		{"__ZN14AmdTtlServices13initializePrmEv", wrap_TtlInitializePrm, org_TtlInitializePrm},
	};
	for (auto &r : requests) {
		if ((s2 || s3) && stage2Skips(r.symbol, s3))
			continue;
		if (!patcher.routeMultiple(index, &r, 1, address, size))
			LOG("failed to route %s (err %d)", r.symbol, patcher.getError());
		patcher.clearError();
	}
	org_vbs_post = patcher.solveSymbol(index, "_vbs_post");
	gSkipTasks[0] = patcher.solveSymbol(index, "_PEM_Task_EnableDynamicStateManagement");
	patcher.clearError();
	LOG("pem: skip list %s", gSkipTasks[0] ? "resolved" : "missing");
	if (!checkKernelArgument("-rmbpwrsrc"))
		gTolerateTasks[0] = patcher.solveSymbol(index, "_PEM_Task_NotifyHWOfPowerSource");
	patcher.clearError();
	smuRoute(patcher, index, address, size);
	if (s2)
		LOG("stage 2: ttl_hw_init and psp_hw_init blocked, firmware and golden hooks not installed");
	else
		firmwareRoute(patcher, index, address, size);
	if (s3) {
		// Measurement only (patch 0016); prologues checked position-independent in the 15.8.1 KC.
		KernelPatcher::RouteRequest diag[] {
			{"__ZN14AmdTtlServices14cosWaitForFuncEPvP18cos_wait_for_input", wrap_cosWaitForFunc, org_cosWaitForFunc},
			{"_gc_cos_write_amdlog", wrap_gc_cos_write_amdlog, org_gc_cos_write_amdlog},
			{"_gvm_cos_write_amdlog", wrap_gvm_cos_write_amdlog, org_gvm_cos_write_amdlog},
			// 610M fixes (patch 0017), same prologue check.
			{"_psp_asd_load", wrap_psp_asd_load, org_psp_asd_load},
			{"_psp_asd_unload", wrap_psp_asd_unload, org_psp_asd_unload},
			{"_gc_check_grbm_cam_remap_10_3", wrap_gc_check_grbm_cam_remap_10_3, org_gc_check_grbm_cam_remap_10_3},
			{"_gc_golden_settings_execution", wrap_gc_golden_settings_execution, org_gc_golden_settings_execution},
			{"_vm_clean_primary_page_table", wrap_vm_clean_primary_page_table, org_vm_clean_primary_page_table},
			{"_gc_10_3_1_initialize_utcl2_bypass_groups", wrap_gc_10_3_1_initialize_utcl2_bypass_groups,
			 org_gc_10_3_1_initialize_utcl2_bypass_groups},
		};
		unsigned routed = 0;
		for (auto &r : diag) {
			if (patcher.routeMultiple(index, &r, 1, address, size))
				routed++;
			else
				LOG("failed to route %s (err %d)", r.symbol, patcher.getError());
			patcher.clearError();
		}
		LOG("stage 3: %u of 9 stage-3 hooks installed (3 measurement, 6 fixes: asd load, asd unload, cam, golden, gart clean, utcl2 harvest)", routed);
		LOG("stage 3: ttl_hw_init runs only if the preflight passes; wake POST hooks not installed");
	}
	LOG("HWLibs hooks installed");
}

// Lilu only inspects the head of the kmod list when a kext loads, and on this setup it never
// reports the AMD kexts mapped from the System KC. So we route OSKext::start ourselves and scan
// the kmod list for HWLibs before any kext starts; HWLibs starts before AMDRadeonX6000 (which
// runs TTL init), so the hooks are in place in time.
static KernelPatcher *gPatcher;
static kmod_info_t **gKmods;
static bool hooked[arrsize(kexts)];
static mach_vm_address_t orgOSKextStart;

static void routePciDevid(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);

// Bare metal: every async USB transfer (control/bulk/interrupt) completes only at the next MFINDEX
// wrap, i.e. up to 2048 ms late (BT fw 252-B fragments ~4 s each, slow enumeration on XHC1, boot
// busy timeouts). AppleUSBXHCIRequest::prepare puts Interrupter Target 1 (io interrupter) into every
// TRB. These AMD xHCs offer one MSI message (ctl 0081) while macOS runs 3 interrupters; xhciwatch
// (10-26 boot) shows i1 ERDP with EHB (bit 3) set all the time and IMAN IP 0 = i1's interrupt was
// sent but never reached AppleUSBXHCI's handler, so i1's ring is only drained when the wrap event
// on i0 runs the io handler too. Linux uses interrupter 0 only. Point those TRBs at interrupter 0:
// primaryInterrupt handles Transfer Events the same way ioInterrupt does (slot/endpoint dispatch).
// Isochronous TRBs (interrupter 2) are left alone. `-rmbxhciintr1` = keep interrupter 1.
static void xhciPrimaryInterrupter(mach_vm_address_t address, size_t size) {
	if (rmbProbe())
		return;  // probe mode: AppleUSBXHCI stays unpatched
	if (checkKernelArgument("-rmbxhciintr1")) {
		LOG("xhciintr: disabled (-rmbxhciintr1)");
		return;
	}
	// 15.8.1 AppleUSBXHCI; off = byte holding 0x40 of the 0x400000 interrupter-target-1 immediate
	static const struct {
		const char *name;
		uint8_t find[16];
		uint8_t len, off;
	} sites[] {
		{"setup", {0x48, 0x89, 0x01, 0xc7, 0x41, 0x08, 0x08, 0x00, 0x40, 0x00}, 10, 8},
		{"normal", {0xc7, 0x44, 0x08, 0x08, 0x00, 0x00, 0x40, 0x00, 0xc7, 0x44, 0x08, 0x0c, 0x21, 0x04, 0x00, 0x00}, 16, 6},
		{"data", {0x44, 0x09, 0xf1, 0x81, 0xc9, 0x00, 0x00, 0x40, 0x00, 0x42, 0x89, 0x4c, 0x2a, 0x08}, 14, 7},
		{"event", {0x48, 0xc7, 0x04, 0x18, 0x00, 0x00, 0x00, 0x00, 0xc7, 0x44, 0x18, 0x08, 0x00, 0x00, 0x40, 0x00}, 16, 14},
		{"status", {0xc7, 0x44, 0x08, 0x08, 0x00, 0x00, 0x40, 0x00, 0xc7, 0x44, 0x08, 0x0c, 0x00, 0x18, 0x00, 0x00}, 16, 6},
		{"sparse", {0x41, 0xb8, 0x00, 0x00, 0x40, 0x00, 0x44, 0x89, 0x44, 0x3e, 0x08}, 11, 4},
	};
	auto p = reinterpret_cast<uint8_t *>(address);
	size_t hits[arrsize(sites)] {}, total = 0;
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) {
		LOG("xhciintr: kernel writing failed");
		return;
	}
	for (size_t s = 0; s < arrsize(sites); s++) {
		for (size_t i = 0; i + sites[s].len <= size; i++) {
			if (memcmp(p + i, sites[s].find, sites[s].len))
				continue;
			p[i + sites[s].off] = 0;
			hits[s]++;
			total++;
		}
	}
	MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	LOG("xhciintr: AppleUSBXHCI @%llx size %zx: TRB interrupter target 1 -> 0 in %zu places (setup %zu normal %zu data %zu event %zu status %zu sparse %zu)",
		address, size, total, hits[0], hits[1], hits[2], hits[3], hits[4], hits[5]);
}

// Lilu calls our onPatcherLoad callback (which routes OSKext::start) BEFORE it loads the kinfos of
// our kexts[] (kern_api.cpp: callbacks, then loadKinfo per stored kext). A kext starting on another
// CPU in that window ran scanKmods with loadIndex still Unloaded (0 = the kernel's kinfo): the
// IOPCIFamily route failed for good, the device-id spoof never applied, HWLibs saw 1681
// (ttl_initialize = 1) and WindowServer panicked "Failed to send PPLIB IRI to Accelerator".
// Skip such a kext until Lilu has filled its loadIndex; a later OSKext::start retries it.
static bool kinfoReady(size_t i) {
	if (kexts[i].loadIndex != KernelPatcher::KextInfo::Unloaded)
		return true;
	static bool logged[arrsize(kexts)];
	if (!logged[i])
		logged[i] = true, LOG("kinfo: %s seen before Lilu loaded its kinfo, retry later", kexts[i].id);
	return false;
}

static void scanKmods() {
	// Stage 1: no kext is hooked or patched. Stage 2: IOPCIFamily, HWLibs and the framebuffer only
	// (not the accelerator, AppleBacklight, AGDC or AppleUSBXHCI). Stage 3: stage 2 plus the
	// accelerator. Stage 0: everything.
	uint32_t stage = rmbStage();
	if (!gKmods || stage == 1)
		return;
	bool full = stage == 0;
	static bool agdcFound, xhciFound;
	for (auto kmod = *gKmods; kmod; kmod = kmod->next) {
		if (full && !agdcFound && !strncmp(kmod->name, "com.apple.AppleGraphicsDeviceControl", KMOD_MAX_NAME)) {
			agdcFound = true;
			displaySetAgdcBase(kmod->address);
		}
		if (full && !xhciFound && !strncmp(kmod->name, "com.apple.driver.usb.AppleUSBXHCI", KMOD_MAX_NAME)) {
			xhciFound = true;
			xhciPrimaryInterrupter(kmod->address, kmod->size);
		}
		for (size_t i = 0; i < (full || stage == 3 ? 3 : 2); i++) {  // 0 = HWLibs, 1 = Framebuffer, 2 = Accelerator
			if (hooked[i] || strncmp(kmod->name, kexts[i].id, KMOD_MAX_NAME) || !kinfoReady(i))
				continue;
			hooked[i] = true;
			auto size = gPatcher->updateRunningInfo(kexts[i].loadIndex, kmod->address, kmod->size);
			LOG("found %s, size %zx", kexts[i].id, size);
			if (i == 0)
				gHWLibsBase = kmod->address,
				processHWLibs(*gPatcher, kexts[i].loadIndex, kmod->address, size);
			else if (i == 1)
				processFramebuffer(*gPatcher, kexts[i].loadIndex, kmod->address, size);
			else
				probeRouteAccel(*gPatcher, kexts[i].loadIndex, kmod->address, size);
		}
		auto &bl = kexts[BacklightIdx];
		if (full && !hooked[BacklightIdx] && !strncmp(kmod->name, bl.id, KMOD_MAX_NAME) && kinfoReady(BacklightIdx)) {
			hooked[BacklightIdx] = true;
			auto size = gPatcher->updateRunningInfo(bl.loadIndex, kmod->address, kmod->size);
			LOG("found %s, size %zx", bl.id, size);
			displayRouteBacklight(*gPatcher, bl.loadIndex, kmod->address, size);
		}
		auto &pci = kexts[PciIdx];
		if (!hooked[PciIdx] && !strncmp(kmod->name, pci.id, KMOD_MAX_NAME) && kinfoReady(PciIdx)) {
			hooked[PciIdx] = true;
			auto size = gPatcher->updateRunningInfo(pci.loadIndex, kmod->address, kmod->size);
			LOG("found %s, size %zx", pci.id, size);
			routePciDevid(*gPatcher, pci.loadIndex, kmod->address, size);
		}
		// cfg-v43: the reusable orphaned VRAM pool lives in IOAcceleratorFamily2. Route its native
		// prune while the accelerator path is active (stage 0 or 3); stage 1/2 leave it untouched.
		auto &iof2 = kexts[IOF2Idx];
		if ((full || stage == 3) && !hooked[IOF2Idx] && !strncmp(kmod->name, iof2.id, KMOD_MAX_NAME) &&
		    kinfoReady(IOF2Idx)) {
			hooked[IOF2Idx] = true;
			auto size = gPatcher->updateRunningInfo(iof2.loadIndex, kmod->address, kmod->size);
			LOG("found %s, size %zx", iof2.id, size);
			orphanRoute(*gPatcher, iof2.loadIndex, kmod->address, size);
		}
	}
}

// The AMD kexts read the PCI device ID from config space (IOPCIDevice::extendedConfigRead*),
// not from the device-id property. In the VM QEMU's x-pci-device-id faked it; on bare metal
// they see the real 1002:1681 and HWLibs rejects the device (ttl_initialize = 1, then the
// "Failed to send PPLIB IRI to Accelerator" panic). Report 73ff like the VM did.
static mach_vm_address_t orgPciRead8, orgPciRead16, orgPciRead32;
static bool gDevidLogged, gRevisionLogged;
// -rmbrevc7: also present the 610M's PCI revision C1 as C7. Off by default: C1 is expected to be a
// row of Navi 23's table already (RX 6600 XT). For when ttlSetDeviceCapabilityEntry returns 0.
static bool gRevC1ToC7;

// 24H32's TTL checks both device ID and PCI revision before software init. This RedmiBook
// reports revision 02, absent from Navi 23's table; its c7 row has the same capability payload
// as the other Navi 23 rows. Keep the existing identity consistent across config-read widths.
static uint32_t rembrandtPciRevision(void *dev, uint64_t off, uint32_t value) {
	uint32_t rev = value & 0xFF;
	if (off != kIOPCIConfigRevisionID || (rev != 0x02 && !(rev == 0xC1 && gRevC1ToC7)))
		return value;
	auto read16 = reinterpret_cast<uint16_t (*)(void *, uint64_t)>(orgPciRead16);
	if (read16(dev, kIOPCIConfigVendorID) != 0x1002 || read16(dev, kIOPCIConfigDeviceID) != 0x1506)
		return value;
	if (!gRevisionLogged)
		gRevisionLogged = true, LOG("pcidevid: PCI revision %02x -> c7", rev);
	return (value & ~0xFFU) | 0xC7;
}

static uint8_t wrapPciRead8(void *dev, uint64_t off) {
	auto value = FunctionCast(wrapPciRead8, orgPciRead8)(dev, off);
	return rembrandtPciRevision(dev, off, value);
}

static uint16_t wrapPciRead16(void *dev, uint64_t off) {
	auto v = FunctionCast(wrapPciRead16, orgPciRead16)(dev, off);
	if (off == kIOPCIConfigDeviceID && v == 0x1506 && FunctionCast(wrapPciRead16, orgPciRead16)(dev, 0) == 0x1002) {
		if (!gDevidLogged)
			gDevidLogged = true, LOG("pcidevid: config read16 1506 -> 73ff");
		v = 0x73ff;
	}
	return rembrandtPciRevision(dev, off, v);
}

static uint32_t wrapPciRead32(void *dev, uint64_t off) {
	auto v = FunctionCast(wrapPciRead32, orgPciRead32)(dev, off);
	if (off == kIOPCIConfigVendorID && v == 0x15061002) {
		if (!gDevidLogged)
			gDevidLogged = true, LOG("pcidevid: config read32 15061002 -> 73ff1002");
		v = 0x73ff1002;
	}
	return rembrandtPciRevision(dev, off, v);
}

static void routePciDevid(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (checkKernelArgument("-rmbnopcidevid")) {
		LOG("pcidevid: disabled (-rmbnopcidevid)");
		return;
	}
	gRevC1ToC7 = checkKernelArgument("-rmbrevc7");
	KernelPatcher::RouteRequest reqs[] {
		{"__ZN11IOPCIDevice20extendedConfigRead16Ey", wrapPciRead16, orgPciRead16},
		{"__ZN11IOPCIDevice20extendedConfigRead32Ey", wrapPciRead32, orgPciRead32},
		{"__ZN11IOPCIDevice19extendedConfigRead8Ey", wrapPciRead8, orgPciRead8},
	};
	if (patcher.routeMultiple(index, reqs, arrsize(reqs), address, size))
		LOG("pcidevid: IOPCIDevice config reads routed");
	else
		LOG("pcidevid: route FAILED (err %d)", patcher.getError());
	patcher.clearError();
}

static bool pciIdentitySeen() { return gDevidLogged; }

uint32_t thermalPciRead(void *pci, unsigned offset) {
	return orgPciRead32 ? FunctionCast(wrapPciRead32, orgPciRead32)(pci, offset) : UINT32_MAX;
}

bool thermalPciIdentity(void *pci) {
	return thermalPciRead(pci, kIOPCIConfigVendorID) == 0x15061002 &&
	       (thermalPciRead(pci, kIOPCIConfigRevisionID) & 0xFF) == 0xC1 &&
	       thermalPciRead(pci, kIOPCIConfigSubSystemVendorID) == 0x8b27103c;
}

static OSReturn wrapOSKextStart(void *kext, bool startDependencies) {
	scanKmods();
	return FunctionCast(wrapOSKextStart, orgOSKextStart)(kext, startDependencies);
}

static void pluginStart() {
	// 610M port: staged bring-up (rmb.hpp). Stage 1 keeps the PCI publish notifier (for the ipdisc.cpp
	// probe) and the disk log; every code patch and every hardware write is skipped, except
	// ipdisc.cpp's MM_INDEX / MM_INDEX_HI pair (saved and restored). Stage 2 adds the identity and
	// software-init hooks (scanKmods) and one GetSmuVersion query.
	uint32_t stage = rmbStage();
	if (stage == 1)
		LOG("starting at stage 1: no kext hooks, only MM_INDEX/MM_INDEX_HI written and restored (rmbstage=2 = identity + software init, -rmbnoprobe = full driver)");
	else if (stage == 2)
		LOG("starting at stage 2: identity + software init hooks, hardware init blocked, writes: MM_INDEX pair + one GetSmuVersion (-rmbnoprobe = full driver)");
	else if (stage == 3)
		LOG("starting at stage 3: stage 2 + firmware and accelerator hooks; hardware init (PSP, firmware, GC) runs if the preflight passes; headless, display engine untouched (-rmbnoprobe = full driver)");
	else
		LOG("starting");
	ihQuiesceAtBoot();
	// Registering the kexts makes Lilu build their symbol tables (kinfos) for us.
	if (stage != 1)
		lilu.onKextLoadForce(kexts, arrsize(kexts));
	lilu.onPatcherLoadForce([](void *, KernelPatcher &patcher) {
		gPatcher = &patcher;
		thermalResolve(patcher);
		gKmods = reinterpret_cast<kmod_info_t **>(patcher.solveSymbol(KernelPatcher::KernelID, "_kmod"));
		LOG("patcher ready, kmod list %s, hwlibs kinfo %zu", gKmods ? "found" : "missing", kextHWLibs.loadIndex);
		KernelPatcher::RouteRequest req {"__ZN6OSKext5startEb", wrapOSKextStart, orgOSKextStart};
		if (rmbStage() == 1)
			LOG("probe: OSKext::start not routed, umd/xhci/kext hooks not installed");
		else if (!patcher.routeMultiple(KernelPatcher::KernelID, &req, 1))
			LOG("failed to route OSKext::start (err %d)", patcher.getError());
		patcher.clearError();
		umdRoute(patcher);
		diskLogStart(patcher);
		ptScanInit(patcher);
	});
}

static const char *bootargOff[] {"-rmbgfxoff"};
static const char *bootargDebug[] {"-rmbgfxdbg"};
static const char *bootargBeta[] {"-rmbgfxbeta"};

PluginConfiguration ADDPR(config) {
	xStringify(PRODUCT_NAME),
	parseModuleVersion(xStringify(MODULE_VERSION)),
	LiluAPI::AllowNormal | LiluAPI::AllowSafeMode | LiluAPI::AllowInstallerRecovery,
	bootargOff, arrsize(bootargOff),
	bootargDebug, arrsize(bootargDebug),
	bootargBeta, arrsize(bootargBeta),
	KernelVersion::BigSur,
	KernelVersion::Sequoia,
	pluginStart
};
