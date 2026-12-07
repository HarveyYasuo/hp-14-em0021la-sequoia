//
//  RembrandtGfx shared declarations.
//

#pragma once

#include <Headers/kern_patcher.hpp>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPM.h>

// Kernel printf reaches the serial port (boot-arg serial=3) for the whole boot; IOLog stops being
// mirrored there once os_log takes over, and kprintf only works early.
extern "C" int printf(const char *fmt, ...) __printflike(1, 2);
#define LOG(fmt, ...) printf("RembrandtGfx: " fmt "\n", ##__VA_ARGS__)
// -rmbverbose: bulk bring-up tracing (DAL log, DAL write log, DMUB ring dumps, register
// snapshots). Off by default: ~1 MB of synchronous serial printf slows the whole boot.
bool rmbVerbose();
// 610M port: staged bring-up. rmbStage() is
//   1  default (also rmbstage=1 or any unknown value): no kernel or kext code patched, no write to PCI
//      config space or to the USB4 router; the only GPU registers written are MM_INDEX and MM_INDEX_HI
//      (saved and restored) by ipdisc.cpp, which logs the PCI identity and the IP discovery table
//      ("probe:" lines). -rmbprobero: not even those two.
//   2  rmbstage=2: stage 1 plus the PCI identity hooks, the HWLibs identity / software-init hooks and
//      a headless, write-blocking set of framebuffer hooks. ttl_hw_init and psp_hw_init fail before
//      Apple's code runs; mmioWrite passes only the three mailbox writes of one GetSmuVersion query.
//   3  rmbstage=3: stage 2 plus the firmware and accelerator hooks, and hardware init (PSP, firmware
//      load, GC) is let through, still headless and without touching the display engine or the
//      DMCUB. Until the preflight in front of ttl_hw_init passes (rmbStage3Armed) every write rule
//      is stage 2's; if it fails, ttl_hw_init is blocked as at stage 2. -rmbpsponly stops after
//      Apple's psp_hw_init; -rmbmode2 sends the MODE2 reset (not sent otherwise).
//   0  full driver as upstream: only with -rmbnoprobe (and without -rmbprobe, which wins).
// rmbProbe() = stage 1, 2 or 3.
uint32_t rmbStage();
bool rmbProbe();
bool vcnBackendVideoHooksReady();
bool smuVcnPower();
bool rmbStage3Armed();
// Stage 3 preflight inputs: the discovery table read at this boot (ipdisc.cpp), the PMFW's answer
// (smu.cpp), the embedded firmware set and its hooks (firmware.cpp), the GC version HWLibs read.
bool ipDiscIs(uint32_t hwId, uint32_t major, uint32_t minor, uint32_t rev, uint32_t base0, uint32_t base1);
bool smuPmfwOk();
void smuStage3BeforeHwInit();
bool firmwareReady(const char *set);
uint32_t gcHwVersion();
class IOService;
void ipDiscProbe(IOService *svc);
void ipDiscReplay();
void safeModesLog();
// display.cpp: inject one DMUB inbox command (reply = slot contents after the fw consumed it); DAL link of the
// external DP/HDMI stream (0 = none).
bool dmubInjectCmd(const uint32_t *cmd, uint32_t *reply);
uint32_t extLink();

// Generic six-argument shape: SysV passes the first six integer args in registers, so wrapping
// a function with fewer args this way is safe.
using Fn6 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

// GPU register aperture (BAR5, 512 KB), mapped on first use. Offsets are dword indices.
uint32_t mmioRead(uint32_t reg);
void thermalStart();
void thermalResolve(KernelPatcher &patcher);
enum class ThermalTransition { Init, Reset, PowerUp, PowerDown };
enum : unsigned { ThermalTtlHooks = 1, ThermalHardwareResetHook = 2, ThermalSdmaResetHook = 4,
                  ThermalRequiredHooks = ThermalTtlHooks | ThermalHardwareResetHook | ThermalSdmaResetHook };
void thermalBeginTransition(bool reset);
void thermalEndTransition(ThermalTransition action);
void thermalHooksReady(unsigned flags);
void thermalPowerTransition(bool awake);
bool thermalCachedSp78(uint16_t &encoded);
const char *thermalSmcStatus();
int thermalPublishSmc();
bool thermalPowerNotifierReady();
void thermalOnVblank(uint64_t rasterSampleTime);
bool thermalPciIdentity(void *pci);
uint32_t thermalPciRead(void *pci, unsigned offset);
void mmioWrite(uint32_t reg, uint32_t value);
// Patch 0038: set by display.cpp (gopfb) with -rmbgopflip; lets stage 3 write HUBP0's primary surface
// address (0x3aca/0x3acb) and nothing else of the display engine. Defined in mmio.cpp.
extern bool gGopFlipWrites;
void applyGcGolden();
void haltGfxEngines(const char *why);
void smuExitReset(const char *tag);
void startGoldenGuard();
void diskLogStart(KernelPatcher &patcher);
void diskLogSleep(bool sleeping);
// Between WillSleep and wake: true. diskLogSync writes the log out now (waits ≤ ms).
bool diskLogSleeping();
// Sleep entry as a priority sleep/wake client sees it: WillSleep from full wake, but from dark
// wake only a capability change that drops the CPU (no WillSleep; 10-27 BM run: USB4 SLP, KIQ
// skip and wakepost all missed). S3 resume into dark wake = capability change that brings the CPU
// back, with no HasPoweredOn until full wake.
inline bool cpuCapChange(UInt32 type, void *arg, bool gain) {
	auto p = static_cast<const IOPMSystemCapabilityChangeParameters *>(arg);
	if (type != kIOMessageSystemCapabilityChange || !p)
		return false;
	if (!(p->changeFlags & (gain ? kIOPMSystemCapabilityDidChange : kIOPMSystemCapabilityWillChange)))
		return false;
	bool from = p->fromCapabilities & kIOPMSystemCapabilityCPU, to = p->toCapabilities & kIOPMSystemCapabilityCPU;
	return gain ? !from && to : from && !to;
}
inline bool sleepEntering(UInt32 type, void *arg) {
	return type == kIOMessageSystemWillSleep || cpuCapChange(type, arg, false);
}
// WillSleep..startKIQ/wake: Apple's KIQ submits fail at once instead of waiting 5 s on the MEC.
extern volatile bool gKiqSleepSkip;
void diskLogSync(unsigned ms);
void syncSdmaAddrConfig(const char *when);
void dmubPollerStart();
void dmubResetForLoad();
void inboxReset();
// VBIOSSMC (Rembrandt display SMU mailbox) message; returns the response, arg reg holds the granted value.
uint32_t vbiosSmcSend(uint32_t msg, uint32_t param);
void edpPanelPowerLost();
// System shutdown/sleep is coming: let DAL turn the eDP panel off for real (nullptr: stop).
void edpAllowPowerOff(const char *why);
// Send the panel power-off DAL sent earlier (and we NULLed) ourselves, before shutdown resets the GPU.
void edpPowerOffNow(const char *why);
// Post-S3: re-trigger a panel connect if WindowServer leaves the display on with no OTG running.
extern bool gWakeWatchArmed;
extern bool gWakePost;  // kern_start.cpp: force VBIOS POST at the next power_up_event
void panelWakeWatch();
void panelRetrain();
// PWRSEQ0 long-S3 death diagnostics (display.cpp): boot snapshot, arm after wake vbs_post, poll from dmub poller.
void pwrseqDiagBoot();
void pwrseqWakeArm();
void pwrseqWakeTick();
// eDP link watchdog (display.cpp): checks the sink's lane lock over AUX0 every 2 s, CPU retrain if lost.
void edpLinkWatchStart();
void auxDalTouch(uint32_t hw);
extern bool gEdpLinkPause;
extern volatile bool gEdpLinkKick;
// Ring of the last DAL register writes (reg = DAL index, hw = real index), for post-mortems.
void traceWrite(uint32_t reg, uint32_t hw, uint32_t val);
void traceDump(const char *why);
// eDP PHY A register block (RDPCSTX0_RDPCS_TX_CNTL, dword index); reads 0 while the PHY is gated.
constexpr uint32_t PhyA = 0x5df0;
// -rmbphypoll: CPU reads of RDPCSTX0 around every DAL access and every poller tick. Off by default:
// the RDPCS bus is shared with the DMUB firmware's PHY CR accesses (Linux never reads it from the CPU),
// and a cold PHY (S3 wake) died right after one of these reads.
bool phyPollOn();
// RDPCSTX0 for log lines: the real value with -rmbphypoll, else 0xeeeeeeee (not read).
uint32_t phyPeek();
// AppleGraphicsDeviceControl load address (its __TEXT), for AGDC statics.
void displaySetAgdcBase(mach_vm_address_t base);
void displayRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
// Stage 2 variant: register hooks only, writes dropped; false if any of them could not be installed.
bool displayRouteStage2(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
// Sub-stage 4a (rmbstage=3 plus -rmbfbstubs): opens framebuffer 0 once the accelerator is up.
void displayStage4aOpen(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
// AppleBacklight (AppleIntelPanelA under PNLF): panel table so it publishes "brightness".
void displayRouteBacklight(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
bool mmioAvailable();
bool publishSmuIfProbe(OSDictionary *result);
// Disable + drain the IH rings left running by a previous VM run (INTx stuck asserted otherwise).
void quiesceIh(const char *why);
// Patch 0027 (-rmbgopcensus): read-only census of the display mode the firmware left lit.
void displayGopCensus(const char *when);
// Patch 0028 (-rmbgopfb): the stubs serve the firmware-lit mode (routes, VBL/transaction timer).
void displayRouteGopFb(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
bool displayGopFbOn();
IOReturn displayGopFbEnable(void *fb);  // kIOReturnSuccess once routed and the inherited mode is usable
// Patch 0026: stops the interrupt ring and the MSI source if the kext started them (power handler).
void irqStopForShutdown(const char *why);
// Patch 0025: turns interrupt rings off for shutdown.
void ihStopNow(const char *why);
// Record the read pointer acknowledged through Apple's ring 0 register writer.
void ihRecordRing0Ack(uint32_t value);
// Patch 0025: 0 = stage 2/3 drops every framebuffer-kext register write; 1 = OSSSYS (IH) and
// GC/SDMA0 writes pass, the rest is dropped; 2 = everything dropped. In 1 and 2 each write is logged.
extern volatile uint32_t gIrqWriteMode;
extern volatile uint32_t gIrqWritePassed, gIrqWriteDropped;
void ihQuiesceAtBoot();
int gpuIrqState(char *buf, int n);
// get-wptr wrapper: calls, IH ring entries clflushed, entries that were stale in the CPU cache.
void ihFlushStats(uint32_t &calls, uint32_t &entries, uint32_t &stale);
// IH entries seen by the ihflush wrapper: per client id (low 5 bits) and DCE (client 4) per src id.
extern volatile uint32_t gIhClient[32], gIhDceSrc[256];
// NVMe + xHCI controllers (saved at PCI publish): PCI status and MSI / MSI-X target CPU + vector.
int pciIrqTargets(char *buf, int n);
// Line logged AND kept for the disk-stall panic text, which prints the kept lines first (the
// NVRAM panic record holds only ~2.5 KB, newest-lines selection cut the decisive ones before).
void panicKeep(const char *fmt, ...) __printflike(1, 2);
// Panic at once with the kept lines first ("disk log write stuck 0 s" header).
[[noreturn]] void keepPanic();
// Register write seen by our hooks; recorded only on CPU 0 inside the eoi0 window.
void eoi0Note(uint32_t reg, uint32_t val);
// 64-bit read from CPU-visible VRAM (BAR0) at a VRAM offset; ~0 if unavailable.
uint64_t vramRead64(uint64_t off);
// Patch 0033 (-rmbhdpwatch): carve-out physical base (FB_OFFSET << 24) and a read of it by physical
// address; with gCarveRead, vramRead64 past the BAR uses it instead of MM_INDEX.
extern bool gCarveRead;
bool readVramRange(uint64_t &base, uint64_t &size);
uint64_t carvePhysBase();
uint64_t carveRead64(uint64_t off);
// 32-bit write to CPU-visible VRAM (BAR0 window only).
bool vramWrite32(uint64_t off, uint32_t value);

// SMU 13.0.1 shim: replaces HWLibs' SMU SWIP entry points (sw_init/hw_init/hw_exit/sw_exit).
void smuRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);

// GC firmware substitution (Navi 23 microcode descriptors -> embedded Rembrandt images).
void firmwareRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);

// VRAM probes (framebuffer memory size, accelerator AMDHWMemory).
void probeRouteFramebuffer(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
void probeRouteAccel(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);

// cfg-v49: v48 collector with cumulative lock_busy wait telemetry settled after release.
void orphanRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
void orphanRouteAccel(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);
void orphanSetHWMem(uint64_t hwmem);  // AMDHWMemory instance, for free/reject counters

// GCVM fault watchdog (logs page-table walks for new faults).
void vmWatchStart();
// -rmbvmprobe (patch 0051): walk the faulting VMID and log the PTE permission bits.
void vmProbeFault(uint64_t va, uint32_t vmid, const char *why);
// -rmbnosubmit: page-table / IH address census against the kernel RAM map (bare-metal stray DMA hunt).
void ptScanInit(KernelPatcher &patcher);
void ptScan(const char *why);
void ptScanVmid(uint32_t vmid, bool quietIfSame = false);
uint64_t ptVmidBase(uint32_t vmid);
void shaderDump(const char *why);  // patch 0033: shader code at a hang, HDP flush remap
void waveDump(const char *why);
void smuClockLog(const char *why);  // patch 0035 (-rmbsmuclk): GFXCLK/FCLK from the PMFW
void smuClockInit();
void smuWatchStop();  // patch 0036: stop the -rmbsmuclkwatch thread (power handler)  // patch 0034: live wave state (PC, STATUS, counters) at a hang
extern bool gWaveDump;  // -rmbwavedump
void mmhubDump(const char *why);  // 0 when the context is disabled
void gartCensus(const char *when);
// Save the GART at S3 entry; on wake put back PTEs that were valid then and are zero now.
void gartSave();
// Carve-out hashes across S3 (vramcrc.cpp): tags sleep, psp-sleep, wake start, after vbs_post, dark wake,
// full wake; vramCrcTrack keeps pipe 0 cursor/scanout addresses while the panel is on.
void vramCrcStep(const char *tag);
void vramCrcTrack();
void gartRestore(const char *when);

void umdRoute(KernelPatcher &patcher);
