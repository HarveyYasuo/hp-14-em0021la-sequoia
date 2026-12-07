//
//  VRAM probes. The accelerator's VRAM heap comes up empty on the 680M ("Failed to allocate ...
//  0 free memory remaining"), so log what the framebuffer and AMDHWMemory derive VRAM from.
//

#include "rmb.hpp"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSObject.h>
extern "C" unsigned int ml_phys_read_64(addr64_t paddr64);

volatile bool gKiqSleepSkip;

namespace {

mach_vm_address_t orgPopulateMemorySize, orgHWMemInit, orgInitVRAMInfo, orgEnableAllocations,
	orgSetReservedVRAMOffset, orgUpdateHWInfoClocks, orgShouldAllocScanoutDcc, orgSdmaReset, orgResetHardware, orgPageOnOff, orgDoStretch, orgDoClear, orgDoExpand,
	orgAccelSubmitCommands;

uint64_t q(uint64_t obj, uint32_t off) { return *reinterpret_cast<uint64_t *>(obj + off); }

// AmdAsicInfoNavi2: +0x120 RCC_CONFIG_MEMSIZE << 20, +0x128 CONFIG_APER_SIZE << 20,
// +0x12c CONFIG_REG_APER_SIZE.
uint64_t wrapPopulateMemorySize(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgPopulateMemorySize)(self, b, c, d, e, f);
	LOG("populateMemorySize: memsize %llx aper %x reg aper %x; fb loc base %llx top %llx offset %llx",
		q(self, 0x120), *reinterpret_cast<uint32_t *>(self + 0x128), *reinterpret_cast<uint32_t *>(self + 0x12c),
		q(self, 0x110), q(self, 0x118), q(self, 0x120));
	return r;
}

void dumpHWMem(const char *when, uint64_t self) {
	LOG("hwmem %s: +28 %llx +38 %llx +40 %llx +48 %llx +50 %llx +58 %llx +60 %llx +68 %llx +70 %llx", when,
		q(self, 0x28), q(self, 0x38), q(self, 0x40), q(self, 0x48), q(self, 0x50), q(self, 0x58),
		q(self, 0x60), q(self, 0x68), q(self, 0x70));
}

uint64_t wrapHWMemInit(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgHWMemInit)(self, b, c, d, e, f);
	dumpHWMem(r & 0xFF ? "init ok" : "init FAILED", self);
	return r;
}

uint64_t wrapInitVRAMInfo(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgInitVRAMInfo)(self, b, c, d, e, f);
	dumpHWMem(r & 0xFF ? "initVRAMInfo ok" : "initVRAMInfo FAILED", self);
	return r;
}

uint64_t wrapEnableAllocations(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	dumpHWMem("enableAllocations", self);
	auto r = reinterpret_cast<Fn6>(orgEnableAllocations)(self, b, c, d, e, f);
	LOG("enableAllocations = %llx", r & 0xFF);
	orphanSetHWMem(self);  // v43: free/fixed-free and allocateLargeBlocks reject counters
	vmWatchStart();
	return r;
}

uint64_t wrapSetReservedVRAMOffset(uint64_t self, uint64_t off, uint64_t size, uint64_t d, uint64_t e, uint64_t f) {
	LOG("setReservedVRAMOffset(%llx, %llx)", off, size);
	return reinterpret_cast<Fn6>(orgSetReservedVRAMOffset)(self, off, size, d, e, f);
}

// AMDHardware::updateHWInfoClocks asks PowerPlay (stubbed) for current clocks and stores
// sysClk/memClk (10 kHz units) at +0x198/+0x1a0 -> both 0. AMDAccelDevice::getHardwareInfo
// then rejects every userspace HW-info query (0xe00002bc), so the GL driver's compute device
// stays NULL and anything using CoreImage/CGL crashes (Terminal, iconservicesagent, Dock).
uint64_t wrapUpdateHWInfoClocks(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgUpdateHWInfoClocks)(self, b, c, d, e, f);
	auto sys = reinterpret_cast<uint64_t *>(self + 0x198), mem = reinterpret_cast<uint64_t *>(self + 0x1a0);
	if (!*sys || !*mem) {
		LOG("hwclk: PowerPlay gave sysClk %llu memClk %llu -> 2200/1600 MHz", *sys, *mem);
		if (!*sys) *sys = 220000;
		if (!*mem) *mem = 160000;
		r = 1;
	}
	return r;
}

// Channel restarts (e.g. a hung SDMA0_PAGE) reset the SDMA engine, which may put
// SDMA0_GB_ADDR_CONFIG back to its 0x444 reset value; re-sync it after every reset.
uint64_t wrapSdmaReset(uint64_t self, uint64_t ring, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	thermalBeginTransition(true);
	LOG("sdma-reset: ring type %llu", ring);
	auto r = reinterpret_cast<Fn6>(orgSdmaReset)(self, ring, c, d, e, f);
	syncSdmaAddrConfig("after SDMA reset");
	thermalEndTransition(ThermalTransition::Reset);
	return r;
}

// Patch 0033 (-rmbhdpwatch), measurement only. AMDGFX10HWMemory::programOrClearHDPRegisters(win,
// bar, vramOff, size, clear) (be9a91e) points HDP window win (registers [mem+0x80] + 0x44..0x48 + 6*win,
// undocumented in Linux hdp 5.0/5.2) so a block inside the 256 MB BAR reaches a carve-out offset above
// it. After Apple's call: read the registers back, then (on a thread, 300 ms later, after the CPU wrote)
// compare BAR[bar] with carve[vramOff] and carve[bar] by physical address. Window works: BAR = carve
// at vramOff. Window ignored by the 610M's HDP: BAR = carve at bar (the CPU's data lands in the
// reserved block, the resource stays stale). Nothing is written.
static uint64_t orgProgramHDP, orgMemPrepare, orgMemComplete;
// One slot per HDP window: what was programmed, to compare when the window is taken down.
struct HdpWin { bool valid; uint32_t call, reg46; uint64_t bar, voff, size; const char *who; };
static HdpWin gHdpWin[32];
static uint32_t gHdpCalls, gHdpCompares, gHdpStraddles;

static uint64_t hdpLocal(uint64_t hwmem, uint64_t a) {
	uint64_t mc = q(hwmem, 0x50);
	return a >= mc && a < mc + q(hwmem, 0x40) ? a - mc : a;
}

// First window: does the physical carve-out read agree with the BAR where both reach (offset 0x1000)?
// If not, no verdict below is worth anything.
static void hdpFirst(uint64_t self) {
	uint64_t b = vramRead64(0x1000), c = carveRead64(0x1000), b2 = vramRead64(0x8000000), c2 = carveRead64(0x8000000);
	LOG("hdp: first window; HDP base %x, windows %u; HDP flush remap mem %x reg %x; self-check BAR/carve at 1000: %016llx %016llx, "
		"at 8000000: %016llx %016llx -> %s", *reinterpret_cast<uint32_t *>(self + 0x80), *reinterpret_cast<uint32_t *>(self + 0x2c),
		mmioRead(0xD20 + 0x12d), mmioRead(0xD20 + 0x12e), b, c, b2, c2,
		b == c && b2 == c2 && c != ~0ULL ? "physical path OK" : "PHYSICAL PATH DISAGREES, verdicts invalid");
}

static void hdpNote(uint64_t self, const char *who, uint32_t w, uint64_t bar, uint64_t voff, uint64_t size) {
	uint32_t call = ++gHdpCalls, base = *reinterpret_cast<uint32_t *>(self + 0x80);
	if (call == 1)
		hdpFirst(self);
	uint32_t regs[5];
	for (uint32_t k = 0; k < 5; k++)
		regs[k] = mmioRead(base + 0x44 + k + 6 * w);
	if (call <= 48 || !(call & 63))
		LOG("hdp: #%u %s win %u bar %llx vram %llx size %llx; regs 44..48 = %x %x %x %x %x", call, who, w, bar, voff, size,
			regs[0], regs[1], regs[2], regs[3], regs[4]);
	if (w < arrsize(gHdpWin))
		gHdpWin[w] = {true, call, regs[2], hdpLocal(self, bar), hdpLocal(self, voff), size, who};
}

// Window w is being cleared. Before Apple's call (window still live, the CPU has written through it):
// BAR[bar] and register 0x46. After it (Apple flushed the HDP, hw->0x1f0, then took the window down):
// carve[voff] and carve[bar] by physical address. Window works: BAR_before = carve[voff] != carve[bar].
// Window ignored by the 610M's HDP: BAR_before = carve[bar] != carve[voff] (the CPU's data sits in the
// reserved block, the resource stays stale). Verdict only if 0x46 still held what was programmed.
struct HdpPre { bool on; uint32_t w, now; HdpWin n; uint64_t b[2]; };
static HdpPre hdpBefore(uint64_t self, uint32_t w) {
	HdpPre p {};
	if (w >= arrsize(gHdpWin) || !gHdpWin[w].valid)
		return p;
	p.n = gHdpWin[w];
	gHdpWin[w].valid = false;
	if (gHdpCompares >= 48)
		return p;
	gHdpCompares++;
	p.on = true;
	p.w = w;
	p.now = mmioRead(*reinterpret_cast<uint32_t *>(self + 0x80) + 0x46 + 6 * w);
	p.b[0] = vramRead64(p.n.bar);
	p.b[1] = p.n.size > 0x1000 ? vramRead64(p.n.bar + 0x1000) : 0;
	return p;
}

static void hdpAfter(const HdpPre &p) {
	if (!p.on)
		return;
	for (uint32_t k = 0; k < 2; k++) {
		uint64_t o = k ? 0x1000 : 0;
		if (k && p.n.size <= 0x1000)
			break;
		uint64_t b = p.b[k], cv = carveRead64(p.n.voff + o), cb = carveRead64(p.n.bar + o);
		LOG("hdp: #%u %s win %u +%llx: BAR[bar] before clear %016llx, after: carve[voff] %016llx carve[bar] %016llx -> %s", p.n.call,
			p.n.who, p.w, o, b, cv, cb, p.now != p.n.reg46 ? "undecided (window changed)" : b == cv && b != cb ? "WINDOW WORKS" :
			b == cb && b != cv ? "WINDOW IGNORED (BAR shows its own block)" : b == cv ? "same data, undecided" : "neither");
	}
}

// Kernel-internal CPU access path (prepareForCPUAccess / completeForCPUAccess).
uint64_t wrapProgramHDP(uint64_t self, uint64_t win, uint64_t bar, uint64_t voff, uint64_t size, uint64_t clear) {
	uint32_t w = win & 0xFF;
	HdpPre p {};
	if (clear & 0xFF)
		p = hdpBefore(self, w);
	auto r = reinterpret_cast<Fn6>(orgProgramHDP)(self, win, bar, voff, size, clear);
	if (clear & 0xFF)
		hdpAfter(p);
	else
		hdpNote(self, "cpu-access", w, bar, voff, size);
	return r;
}

// Resource path (AMDAccelResource: shaders, IBs): prepare (be9a6ac) programs the window itself and keeps
// it in [res+0x1bd] (0xff = direct BAR access); it only checks the START against the visible 256 MB
// (+0x5d..+0x6a), so a resource that starts below and ends above goes direct past the BAR's end.
uint64_t wrapMemPrepare(uint64_t self, uint64_t res, uint64_t off, uint64_t size, uint64_t ap, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgMemPrepare)(self, res, off, size, ap, f);
	if (!res || !(r & 0xFF))  // failed prepare (+0x52/+0x55) leaves 0x1bd and *ap untouched
		return r;
	uint32_t w = *reinterpret_cast<uint8_t *>(res + 0x1bd);
	uint64_t vis = q(self, 0x48);
	if (w == 0xff) {
		if (off < vis && off + size > vis && gHdpStraddles++ < 10)
			LOG("hdp: resource %llx off %llx size %llx crosses the visible %llx: direct BAR access past its end (#%u)", res, off, size,
				vis, gHdpStraddles);
	} else if (ap)
		hdpNote(self, "resource", w, *reinterpret_cast<uint64_t *>(ap), off, size);
	return r;
}

uint64_t wrapMemComplete(uint64_t self, uint64_t res, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	HdpPre p {};
	if (res && *reinterpret_cast<uint8_t *>(res + 0x1bd) != 0xff)
		p = hdpBefore(self, *reinterpret_cast<uint8_t *>(res + 0x1bd));
	auto r = reinterpret_cast<Fn6>(orgMemComplete)(self, res, c, d, e, f);
	hdpAfter(p);
	return r;
}

uint64_t wrapResetHardware(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	thermalBeginTransition(true);
	LOG("hw-reset: resetHardware(%llx)", b);
	static uint32_t dumps;
	if ((gCarveRead || gWaveDump || checkKernelArgument("-rmbsmuclk")) && dumps++ < 3) {
		if (gWaveDump)
			waveDump("hang");  // first: before anything else touches the chip
		if (gCarveRead)
			shaderDump("hang");
		smuClockLog("hang");  // patch 0035, no-op without -rmbsmuclk
	}
	auto r = reinterpret_cast<Fn6>(orgResetHardware)(self, b, c, d, e, f);
	syncSdmaAddrConfig("after resetHardware");
	thermalEndTransition(ThermalTransition::Reset);
	return r;
}

// Managed-texture uploads (CPU copy -> GPU) go through pageOnOffBuffer as a UBM blit. Dump the
// src/dst _UBM_SURFINFO (0x2c8 bytes; +0x5c width, +0x60 height) of square 64/96 px surfaces to
// compare a working (no DCC) and a stale (DCC-able RT) upload.
using FnPageOnOff = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
static void dumpSurf(const char *tag, uint64_t si) {
	auto d = reinterpret_cast<const uint32_t *>(si);
	for (uint32_t i = 0; i < 0x2c8 / 4; i += 8)
		LOG("pageon: %s +%03x: %08x %08x %08x %08x %08x %08x %08x %08x", tag, i * 4, d[i], d[i + 1], d[i + 2], d[i + 3],
			i + 4 < 0x2c8 / 4 ? d[i + 4] : 0, i + 5 < 0x2c8 / 4 ? d[i + 5] : 0, i + 6 < 0x2c8 / 4 ? d[i + 6] : 0,
			i + 7 < 0x2c8 / 4 ? d[i + 7] : 0);
}

static thread_t gPageOnThread;

// UBM ops issued from inside a dumped pageOnOffBuffer call (same thread).
template <uint64_t *Org, char Op>
uint64_t wrapUbmOp(uint64_t self, uint64_t info, uint64_t opts, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(*Org)(self, info, opts, d, e, f);
	if (gPageOnThread == current_thread()) {
		auto o = reinterpret_cast<const uint32_t *>(opts);
		LOG("pageon:  ubm %c -> %llx, opts %08x %08x %08x %08x", Op, r & 0xffffffff, o ? o[0] : 0, o ? o[1] : 0,
			o ? o[2] : 0, o ? o[3] : 0);
	}
	return r;
}

uint64_t wrapPageOnOff(uint64_t self, uint64_t src, uint64_t dst, uint64_t srcMap, uint64_t dstMap, uint64_t dir,
	uint64_t srcRect, uint64_t dstRect) {
	static uint32_t dumps;
	uint32_t w = *reinterpret_cast<uint32_t *>(dst + 0x5c), h = *reinterpret_cast<uint32_t *>(dst + 0x60);
	bool dump = w == h && (w == 64 || w == 72 || w == 96) && dumps < 12;
	if (dump)
		gPageOnThread = current_thread();
	auto r = reinterpret_cast<FnPageOnOff>(orgPageOnOff)(self, src, dst, srcMap, dstMap, dir, srcRect, dstRect);
	gPageOnThread = nullptr;
	if (dump) {
		dumps++;
		LOG("pageon: %ux%u dir %llu -> %llu, blt flags %x", w, h, dir, r & 0xff,
			*reinterpret_cast<uint32_t *>(q(self, 0x18) + 0xdd8));
		dumpSurf("src", src);
		dumpSurf("dst", dst);
	}
	return r;
}

// Scanout-capable surfaces (window layers, decoded images, WebGL canvases) get DCC when the
// accelerator's GPUDCCDisplayable flag is set. Our DCN path strips DCC from HUBP (its meta
// addressing is wrong on 3.1.2), and CPU/scanout readers then see raw compressed blocks:
// garbled About-This-Mac image / Launchpad icons, WebGL trails, white flashes.
// -rmbscandcc keeps Apple's behaviour.
bool gKeepScanoutDcc;
uint64_t wrapShouldAllocScanoutDcc(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	if (gKeepScanoutDcc) return reinterpret_cast<Fn6>(orgShouldAllocScanoutDcc)(self, b, c, d, e, f);
	static int n;
	if (n++ < 3) LOG("scandcc: shouldAllocScanoutDcc(%llx, %llx, %llx, %llx) -> 0", b, c, d, e);
	return 0;
}

#define PROBE_TRACE(name)                                                                     \
	mach_vm_address_t org_##name;                                                            \
	uint64_t wrap_##name(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) { \
		LOG(">> " #name "(%llx, %llx)", b, c);                                                                    \
		auto r = reinterpret_cast<Fn6>(org_##name)(a, b, c, d, e, f);                       \
		LOG("<< " #name " = %llx", r);                                                       \
		return r;                                                                            \
	}

PROBE_TRACE(AccelPowerUpHW)
// AMDGFX10Hardware::initHWInfo (run before powerUp) builds the chip description user space gets:
// +0x40, +0x64 SE count, +0x68, +0x6c SH per SE, +0x70 u32 CU masks [se][2], +0xa8, +0xf8 u64
// masks, +0x158.. copies. Dump it to see what the Metal driver is told about Rembrandt.
mach_vm_address_t org_Navi23HwPowerUp;
uint64_t wrap_Navi23HwPowerUp(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	LOG(">> Navi23HwPowerUp");
	auto u = [&](uint32_t off) { return *reinterpret_cast<uint32_t *>(a + off); };
	for (uint32_t off = 0x40; rmbVerbose() && off < 0x1f0; off += 0x20)
		LOG("hwinfo +%03x: %08x %08x %08x %08x %08x %08x %08x %08x", off, u(off), u(off + 4), u(off + 8), u(off + 12),
			u(off + 16), u(off + 20), u(off + 24), u(off + 28));
	auto r = reinterpret_cast<Fn6>(org_Navi23HwPowerUp)(a, b, c, d, e, f);
	LOG("<< Navi23HwPowerUp = %llx", r);
	return r;
}
PROBE_TRACE(HWMemSetVirtualSpace)
PROBE_TRACE(PM4DoStart)
PROBE_TRACE(PM4InitComputeMQD)
PROBE_TRACE(PM4InitGraphicsMQD)

const char *className(uint64_t obj) {
	return obj ? reinterpret_cast<OSObject *>(obj)->getMetaClass()->getClassName() : "(null)";
}

// GC register dump (gc_10_3_0 offsets; GC seg0 0x1260, seg1 0xA000 on both chips).
constexpr uint32_t GC0 = 0x1260, GC1 = 0xA000;
uint32_t gc(uint32_t off) { return mmioRead(GC0 + off); }

void dumpHQD(uint32_t me, uint32_t pipe, uint32_t queue) {
	auto old = gc(0x0dc2);
	mmioWrite(GC0 + 0x0dc2, (queue << 8) | (me << 2) | pipe);  // GRBM_GFX_CNTL
	LOG("hqd me%u pipe%u q%u: active %x vmid %x base %x_%08x rptr %x wptr %x_%x ctl %x db %x mqd %x deq %x",
		me, pipe, queue, gc(0x1fab), gc(0x1fac), gc(0x1fb2), gc(0x1fb1), gc(0x1fb3), gc(0x1fe0), gc(0x1fdf),
		gc(0x1fba), gc(0x1fb8), gc(0x1fa9), gc(0x1fc1));
	if (me == 2) {
		mmioWrite(GC0 + 0x0dc2, (queue << 8) | (me << 2) | pipe);
		LOG("hqd me%u pipe%u q%u: eop %x_%x ctl %x mqd hi %x ctl %x rptr_rep %x_%x wptr_poll %x_%x persist %x ib %x prio %x quantum %x hq_st0 %x hq_ctl0 %x err %x eop_wptr %x",
			me, pipe, queue, gc(0x1fcf), gc(0x1fce), gc(0x1fd0), gc(0x1faa), gc(0x1fcb), gc(0x1fb5), gc(0x1fb4),
			gc(0x1fb7), gc(0x1fb6), gc(0x1fad), gc(0x1fbe), gc(0x1fae), gc(0x1fb0), gc(0x1fc9), gc(0x1fca),
			gc(0x1fdc), gc(0x1fdd));
		mmioWrite(GC0 + 0x0dc2, old);
		LOG("cp: PQ_WPTR_POLL_CNTL %x PQ_STATUS %x ME2P1_INT %x INT_STATUS %x ECC %x CPC_STALL %x CPF_STALL %x CPF_BUSY %x hdr dump me1 %x me2 %x",
			gc(0x1e23), gc(0x1e58), gc(0x1e32), gc(0x1dea), gc(0x1e1a), gc(0x0e26), gc(0x0e29), gc(0x0e28), gc(0x0e2e), gc(0x0e2f));
	}
}

void dumpCP(const char *when) {
	if (!mmioAvailable())
		return;
	LOG("cp %s: GRBM_STATUS %x STATUS2 %x CP_STAT %x CPC_STATUS %x CPC_BUSY %x CPF_STATUS %x MEC_CNTL %x", when,
		gc(0x0da4), gc(0x0da2), gc(0x0f40), gc(0x0e24), gc(0x0e25), gc(0x0e27), gc(0x0f55));
	LOG("cp %s: MEC1 IP %x MEC2 IP %x DB range %x-%x RLC_CNTL %x RLC_STAT %x RLC_CP_SCHED %x CPC_IC_BASE_LO %x", when,
		gc(0x0f48), gc(0x0f49), gc(0x1dfc), gc(0x1dfd), mmioRead(GC1 + 0x4c00), mmioRead(GC1 + 0x4c04),
		mmioRead(GC1 + 0x4ca1), mmioRead(GC1 + 0x584c));
	LOG("gcvm %s: FB %x-%x off %x AGP %x %x-%x SYSAP %x-%x def %x_%x L1TLB %x L2 %x", when,
		gc(0x16fc), gc(0x16fd), gc(0x16e7), gc(0x1700), gc(0x16ff), gc(0x16fe), gc(0x1701), gc(0x1702),
		gc(0x16e9), gc(0x16e8), gc(0x1703), gc(0x15bc));
	LOG("gcvm %s: ctx0 cntl %x pt %x_%08x start %x_%08x end %x_%08x fault status %x addr %x_%08x cntl %x utcl1 cpc %x cpf %x",
		when, gc(0x15fc), gc(0x1668), gc(0x1667), gc(0x1688), gc(0x1687), gc(0x16a8), gc(0x16a7),
		gc(0x15c8), gc(0x15ca), gc(0x15c9), gc(0x15c4), gc(0x1f55), gc(0x1f56));
	// GART (VMID0, flat table): PTE for the faulting page. PT base is the physical address;
	// minus FB_OFFSET << 24 gives the VRAM offset.
	uint64_t ptBase = ((uint64_t)gc(0x1668) << 32 | gc(0x1667)) & ~0xFFFULL;
	uint64_t fbPhys = (uint64_t)(gc(0x16e7) & 0xFFFFFF) << 24;
	uint64_t start = (uint64_t)gc(0x1688) << 32 | gc(0x1687);
	uint64_t fault = (uint64_t)gc(0x15ca) << 32 | gc(0x15c9);
	if (ptBase >= fbPhys && fault >= start) {
		uint64_t pt = ptBase - fbPhys, idx = fault - start;
		LOG("gart %s: pt vram %llx, fault page idx %llx: pte %llx (prev %llx next %llx), pte[0] %llx", when, pt, idx,
			vramRead64(pt + idx * 8), vramRead64(pt + idx * 8 - 8), vramRead64(pt + idx * 8 + 8), vramRead64(pt));
	}
	dumpHQD(1, 0, 0);
	dumpHQD(2, 1, 0);
}

mach_vm_address_t orgSubmitKIQFrame;
uint64_t wrapSubmitKIQFrame(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	// Sleep entry: the MEC never answers Apple's UNMAP here (5 s stamp timeout, VM and BM), and one BM
	// sleep died 3.5 s into that wait. Fail at once like Apple's "KIQ ring is disabled" path (nothing
	// committed, no doorbell); haltGfxEngines + MODE2 stop the queues anyway. Cleared by startKIQ/wake.
	if (gKiqSleepSkip && !checkKernelArgument("-rmbkiqsleep")) {
		static int n;
		if (n++ < 8)
			LOG("sleep: KIQ submit skipped (#%d)", n);
		return 0;
	}
	auto r = reinterpret_cast<Fn6>(orgSubmitKIQFrame)(self, b, c, d, e, f);
	if (!(r & 0xFF)) {
		// Bare-metal sleep entry died ~5 s into IOGraphics' capability change, where the VM showed
		// this failure (normal at S3 entry); skip the register dump then, it may be what hangs.
		if (diskLogSleeping()) {
			LOG("sleep: KIQ submit failed, register dump skipped");
			diskLogSync(1000);
		} else
			dumpCP("KIQ submit failed");
	}
	return r;
}

// The APU only gets a light reset between VM runs (and from the host's amdgpu before that), so HQDs
// mapped earlier are still active and the MEC firmware may be wedged on an old KIQ packet; mapping
// queues again then hangs the KIQ. Halt the CP (as Linux cp_compute_enable/cp_gfx_enable(false)),
// deactivate every HQD by register, and unhalt so the firmware restarts from a clean state.
void cpResetQueues() {
	constexpr uint32_t MecHalt = (1u << 30) | (1u << 28);              // MEC_ME1_HALT | MEC_ME2_HALT
	constexpr uint32_t MeHalt = (1u << 28) | (1u << 26) | (1u << 24);  // ME | PFP | CE
	auto old = gc(0x0dc2);
	LOG("cp reset: MEC_CNTL %x ME_CNTL %x CP_STAT %x", gc(0x0f55), gc(0x0f56), gc(0x0f40));
	mmioWrite(GC0 + 0x0f55, MecHalt);
	mmioWrite(GC0 + 0x0f56, gc(0x0f56) | MeHalt);
	IODelay(100);
	uint32_t n = 0;
	for (uint32_t me = 1; me <= 2; me++)
		for (uint32_t pipe = 0; pipe < 4; pipe++)
			for (uint32_t queue = 0; queue < 8; queue++) {
				mmioWrite(GC0 + 0x0dc2, (queue << 8) | (me << 2) | pipe);
				n += gc(0x1fab) & 1;
				mmioWrite(GC0 + 0x1fb8, 0);  // doorbell control
				mmioWrite(GC0 + 0x1fab, 0);  // CP_HQD_ACTIVE
				mmioWrite(GC0 + 0x1fc1, 0);  // DEQUEUE_REQUEST
				mmioWrite(GC0 + 0x1fb3, 0);  // RPTR
				mmioWrite(GC0 + 0x1fdf, 0);  // WPTR
				mmioWrite(GC0 + 0x1fe0, 0);
				mmioWrite(GC0 + 0x1fdc, 0);  // CP_HQD_ERROR
			}
	for (uint32_t pipe = 0; pipe < 2; pipe++) {
		mmioWrite(GC0 + 0x0dc2, pipe);
		n += gc(0x1e80) & 1;
		mmioWrite(GC0 + 0x1e80, 0);  // CP_GFX_HQD_ACTIVE
		mmioWrite(GC0 + 0x1e93, 0);
	}
	mmioWrite(GC0 + 0x0dc2, old);
	mmioWrite(GC0 + 0x0f56, gc(0x0f56) & ~MeHalt);
	mmioWrite(GC0 + 0x0f55, 0);
	IODelay(1000);
	LOG("cp reset: %u active queues deactivated; MEC_CNTL %x ME_CNTL %x CP_STAT %x MEC1 IP %x MEC2 IP %x",
		n, gc(0x0f55), gc(0x0f56), gc(0x0f40), gc(0x0f48), gc(0x0f49));
}

// Logging copy of AMDGFX10KIQHWChannel::startKIQ(gpuAddr, gpuAddr2, spec, out).
mach_vm_address_t gAccelBase;
uint64_t wrapStartKIQ(uint64_t self, uint64_t a1, uint64_t a2, uint64_t spec, uint64_t, uint64_t) {
	auto ring = q(self, 0x30);
	struct { uint32_t r0, r4; uint64_t r8, r10, r18, r20, r28, r30; } in {};
	in.r0 = *reinterpret_cast<uint32_t *>(ring + 0x84) & ~3u;
	in.r4 = 0x80;
	in.r8 = q(ring, 0x48), in.r10 = q(ring, 0xb8), in.r18 = q(ring, 0xd0);
	in.r20 = a1, in.r28 = a2, in.r30 = 0x200;
	uint32_t out[6] {};
	gKiqSleepSkip = false;
	gartRestore("before startKIQ");  // S3 wake: Apple never re-maps the lost kernel GART PTEs
	cpResetQueues();  // every start: boot and S3 wake both find stale HQDs
	// Clear the sticky GCVM protection-fault status so later dumps show only new faults.
	mmioWrite(GC0 + 0x15c4, gc(0x15c4) | 1);
	IODelay(10);
	mmioWrite(GC0 + 0x15c4, gc(0x15c4) & ~1u);
	LOG("startKIQ: fault status cleared -> %x", gc(0x15c8));
	auto owner = q(self, 0x20);
	auto svc = reinterpret_cast<uint64_t (*)(uint64_t)>((*reinterpret_cast<uint64_t **>(owner))[0x2c0 / 8])(owner);
	auto fn = (*reinterpret_cast<uint64_t **>(svc))[0x120 / 8];
	LOG("startKIQ: svc vtable %llx fn %llx (accel base %llx); in %x %x %llx %llx %llx %llx %llx", q(svc, 0), fn, gAccelBase,
		in.r0, in.r4, in.r8, in.r10, in.r18, in.r20, in.r28);
	auto r = static_cast<uint32_t>(reinterpret_cast<uint64_t (*)(uint64_t, uint64_t, uint64_t, void *, void *)>(fn)(svc, 8, 0, &in, out));
	auto sp = reinterpret_cast<uint32_t *>(spec);
	LOG("startKIQ: r %x out %x %x %x (spec %x %x %x) %x%08x", r, out[0], out[1], out[2], sp[0], sp[1], sp[2], out[5], out[4]);
	if (r)
		return r;
	if (out[0] != sp[0] || out[1] != sp[1] || out[2] != sp[2])
		r = 0xe00002bc;
	*reinterpret_cast<uint64_t *>(ring + 0xc0) = *reinterpret_cast<uint64_t *>(&out[4]);
	// The host's amdgpu ran its KIQ on this same HQD; a latched CP_HQD_ERROR (PQ_UTCL1_ERROR) from
	// then survives the APU's light reset and keeps the MEC from servicing the queue. Clear it.
	{
		auto sp2 = reinterpret_cast<uint32_t *>(spec);
		auto old = gc(0x0dc2);
		mmioWrite(GC0 + 0x0dc2, (sp2[2] << 8) | (sp2[0] << 2) | sp2[1]);
		auto err = gc(0x1fdc);
		mmioWrite(GC0 + 0x1fdc, 0);
		LOG("startKIQ: HQD error %x -> %x", err, gc(0x1fdc));
		mmioWrite(GC0 + 0x0dc2, old);
	}
	dumpCP("after startKIQ");
	return r;
}
PROBE_TRACE(KIQMapQueues)
PROBE_TRACE(PM4WaitForActive)

// AMDHardware status word (this+0x18 -> vfunc 0x178, +0x8): bit 0x100 = engines powered,
// 0x200 = engines started. Kept as the originals set them.
void setStatusBit(uint64_t hw, uint16_t bit, bool on) {
	auto obj = *reinterpret_cast<uint64_t *>(hw + 0x18);
	auto fn = reinterpret_cast<uint64_t (*)(uint64_t)>((*reinterpret_cast<uint64_t **>(obj))[0x178 / 8]);
	auto w = reinterpret_cast<uint16_t *>(fn(obj) + 0x8);
	*w = on ? (*w | bit) : (*w & ~bit);
}

uint64_t callSlot(uint64_t obj, uint32_t slot) {
	return reinterpret_cast<uint64_t (*)(uint64_t)>((*reinterpret_cast<uint64_t **>(obj))[slot / 8])(obj);
}

// AMDHardware::powerUpHWEngines: engines[0..10] at +0x3b0, each ->powerUp (slot 0x138).
uint64_t wrapPowerUpHWEngines(uint64_t hw, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	bool ok = true;
	for (uint32_t i = 0; i < 11 && ok; i++) {
		auto e = *reinterpret_cast<uint64_t *>(hw + 0x3b0 + i * 8);
		if (!e)
			continue;
		ok = callSlot(e, 0x138) & 0xFF;
		LOG("engine %u %s powerUp = %d", i, className(e), ok);
	}
	setStatusBit(hw, 0x100, ok);
	return ok;
}

// AMDHardware::startHWEngines: 2 + 2 * byte[+0xc2] engines from +0x3b8, each ->start (0x148).
uint64_t wrapStartHWEngines(uint64_t hw, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	uint32_t n = 2 + 2 * *reinterpret_cast<uint8_t *>(hw + 0xc2);
	bool ok = true;
	syncSdmaAddrConfig("before engine start");
	for (uint32_t i = 0; i < n && ok; i++) {
		auto e = *reinterpret_cast<uint64_t *>(hw + 0x3b8 + i * 8);
		ok = e && (callSlot(e, 0x148) & 0xFF);
		syncSdmaAddrConfig("after engine start");
		LOG("engine slot %u %s start = %d", i + 1, className(e), ok);
		// Rembrandt has a single SDMA instance; Navi 23's SDMA1 slot (start slot 2) has no hardware.
		if (!ok && i + 1 == 2) {
			LOG("engine slot 2: no SDMA1 on Rembrandt, ignoring");
			ok = true;
		}
	}
	setStatusBit(hw, 0x200, ok);
	return ok;
}

// AMDRTHardware::getHWChannel(channelType, priority, index): for SDMA (type 2) it picks engine
// ((caps+0x92 ? 3 : 1) & index) + 1 and ring caps+0x8f, then AMDHardware::getHWChannel(engine, ring).
// Low-priority work (e.g. the VM page-table channel) lands on engine 2 = SDMA1, which Rembrandt
// doesn't have, so its jobs never complete. Same selection, clamped to SDMA0.
mach_vm_address_t orgRTGetHWChannel, gGetHWChannelEngineRing;
uint64_t wrapRTGetHWChannel(uint64_t hw, uint64_t type, uint64_t prio, uint64_t index, uint64_t e, uint64_t f) {
	if ((type & 0xFFFFFFFF) != 2 || !gGetHWChannelEngineRing)
		return reinterpret_cast<Fn6>(orgRTGetHWChannel)(hw, type, prio, index, e, f);
	auto caps = reinterpret_cast<uint8_t *>(callSlot(hw, 0x158));
	uint32_t p = prio & 0xFFFFFFFF, idx = index & 0xFFFFFFFF, ring = 0;
	if (p == 1)
		ring = caps[0x8f];
	else if (p == 0)
		idx = 1, ring = caps[0x8f];
	uint32_t engine = ((caps[0x92] * 2 + 1) & idx) + 1;
	if (engine != 1) {
		static uint32_t logged;
		if (logged++ < 8)
			LOG("getHWChannel: SDMA prio %u index %u -> engine %u ring %u, using SDMA0", p, idx, engine, ring);
		engine = 1;
	}
	return reinterpret_cast<Fn6>(gGetHWChannelEngineRing)(hw, engine, ring, 0, 0, 0);
}

// AMDHWMemory::adjustVRAMAddress(mc): MC address -> GPU physical (Linux amdgpu_gmc_vram_mc2pa), used
// for page-table bases/PDEs. hwmem +0x50 = FB MC base, +0x58 = FB physical offset, +0x40 = VRAM size,
// +0x1b8 = segment count, +0x60 = base - offset. The original range-checks against +0x60 instead of
// the MC base, which only coincides on dGPUs (offset 0); with the UMA carve-out MC addresses fall
// outside and pass through unconverted (VMID page-table base 0xF4_xxxxxxxx).
uint64_t wrapAdjustVRAMAddress(uint64_t hwmem, uint64_t mc, uint64_t, uint64_t, uint64_t, uint64_t) {
	uint64_t fb = q(hwmem, 0x50), phys = q(hwmem, 0x58);
	uint64_t size = q(hwmem, 0x40) * *reinterpret_cast<uint32_t *>(hwmem + 0x1b8);
	uint64_t r = mc >= fb && mc < fb + size ? mc - fb + phys : mc;
	static uint32_t logged;
	if (logged < 6 && r != mc) {
		logged++;
		LOG("adjustVRAMAddress(%llx) -> %llx", mc, r);
	}
	return r;
}

void route(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size,
	KernelPatcher::RouteRequest *reqs, size_t count) {
	for (size_t i = 0; i < count; i++) {
		if (!patcher.routeMultiple(index, &reqs[i], 1, address, size))
			LOG("failed to route %s (err %d)", reqs[i].symbol, patcher.getError());
		else if (!strcmp(reqs[i].symbol, "__ZN26AMDRadeonX6000_AMDHardware13resetHardwareEjPj"))
			thermalHooksReady(ThermalHardwareResetHook);
		else if (!strcmp(reqs[i].symbol, "__ZN33AMDRadeonX6000_AMDGFX10SDMAEngine5resetE18_eAMD_HW_RING_TYPEPj"))
			thermalHooksReady(ThermalSdmaResetHook);
		patcher.clearError();
	}
}

}  // namespace

bool gWaveDump;  // patch 0034 (-rmbwavedump); global, outside the anonymous namespace (see 0025)

void probeRouteFramebuffer(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	KernelPatcher::RouteRequest reqs[] {
		{"__ZN31AMDRadeonX6000_AmdAsicInfoNavi218populateMemorySizeEv", wrapPopulateMemorySize, orgPopulateMemorySize},
	};
	route(patcher, index, address, size, reqs, arrsize(reqs));
}

// -rmbnosubmit: bare-metal diagnostic. Drop every user (Metal/WindowServer) command buffer so the
// GPU never runs client work; kernel-internal rings (KIQ, SDMA page tables, blits) are untouched.
// Tells whether the NVMe/xHCI death right after login is caused by GPU command execution.
void wrapAccelSubmitCommands(uint64_t self, uint64_t desc) {
	static uint32_t drops;
	if (++drops <= 5 || drops % 1000 == 0)
		LOG("nosubmit: dropped user command buffer #%u (chan %llx)", drops, self);
	if (drops == 1)
		ptScan("first user command buffer");
}

// Local APIC of every CPU, read on that CPU by an xnu cross-call through xnu's own lapic_ops (xAPIC
// or x2APIC). Registers are lapic_register_t numbers (MMIO offset >> 4): ID 0x02, TPR 0x08,
// PPR 0x0A, ISR 0x10-0x17, IRR 0x20-0x27. The GPU MSI (vector 0x78) goes to APIC 0 like NVMe and
// xHCI; a vector stuck in-service (no EOI) blocks every vector of its priority class and below on
// that CPU while IPIs/timer (0xD0+) still run. A CPU spinning with interrupts off never answers:
// then mp_cpus_call_wait NMIs it and the panic carries its backtrace.
struct LapicOps {
	void (*init)();
	uint32_t (*read)(uint32_t);
	void (*write)(uint32_t, uint32_t);
};
LapicOps **gLapicOps;
int *gIsX2apic;
bool gIerFix;
uint32_t (*gMpCpusCall)(uint64_t, int, void (*)(void *), void *);
int (*gCpuNumber)();

struct LapicSnap {
	uint32_t id, tpr, ppr, isr[8], irr[8];
	uint32_t svr, esr, tmr3, ef, ec, ier[8];
	bool done, ext, ierFixed;
} gLapic[64];

// 10-25 15:55 bt0: CPU 0 sits IDLE in hlt (idle_thread → processor_idle → machine_idle), takes the
// IPI/timer, yet 0x71-0x78 stay in IRR for 10 s with TPR 0 and nothing else in service. The one
// mechanism that holds vectors pending in IRR like that is AMD's extended APIC Interrupt Enable
// Registers (ext-feature 0x400 bit 0 = IER present, ext-control 0x410 bit 0 = IER on, IER 0x480-0x4F0
// one bit per vector, clear = never dispatched). xAPIC MMIO only. If IER is on with the class-7 word
// not all set, set it (-rmbnoierfix off) and read IRR again a moment later.

// CPU 0 sat in class-D service (ppr d0, 10-25 15:40 boot) with every device vector pending: it answers
// the cross-call from inside whatever loop it spins in, so its frame-pointer chain names the loop.
struct Int0 {
	uint64_t thread, rip, cs, rflags, rsp, bt[16];
	int32_t intLevel, preempt;
	uint32_t flavor, btLen;
	uint16_t trapno;
	bool ok;
} gInt0;

// 10-25 16:45 int0: CPU 0 really is in machine_idle's sti;hlt (IF 1), wakes for our IPI, yet 71-78
// stay in IRR. Every read so far was inside the 0xDE handler (ppr d0). At stall dumps the CPU 0 action
// EOIs 0xDE itself (A = ppr/isr/irr with nothing in service), then runs 1 ms with interrupts ON in
// non-hlt code (B). B irr empty + ih rptr moves = the core takes them when awake, only the hlt wake
// fails; still pending with ppr 0 = the core refuses class-7 fixed vectors. xnu's own EOI at the
// end of the handler then finds ISR empty (harmless). -rmbnoeoi0 off.
bool gEoi0Off;
struct Eoi0 {
	LapicSnap a, b;
	uint32_t ppr0, rp0, rp1;
	uint64_t t0, t1;
	volatile bool ok;
} gEoi0;
void lapicRead(LapicSnap &s);

// 10-25 17:00 eoi0 RESULT: in the IF=1 window CPU 0 took the GPU MSI and then stayed >= 250 ms in the
// fb interrupt path (IH ring check → re-arm write → our wrapRawWrite), so the caller's SYNC cross-call
// NMI-panicked first and our line was lost. Long handler or interrupt storm? Every register write CPU
// 0 makes inside the window is recorded (count, first 12, last 12 with time since the window opened).
volatile bool gEoi0Window;
struct Eoi0Write {
	uint32_t reg, val;
	uint64_t t;
};
struct Eoi0Rec {
	Eoi0Write first[12], last[12];
	volatile uint32_t n;
} gEoi0Rec;

void eoi0Note(uint32_t reg, uint32_t val) {
	if (!gEoi0Window || gCpuNumber() != 0)
		return;
	uint32_t i = gEoi0Rec.n++;
	Eoi0Write w {reg, val, mach_absolute_time()};
	if (i < arrsize(gEoi0Rec.first))
		gEoi0Rec.first[i] = w;
	gEoi0Rec.last[i % arrsize(gEoi0Rec.last)] = w;
}

struct KextSummaryHeader {
	uint32_t version, entrySize, num, reserved;
};
KextSummaryHeader **gKextSummaries;

// "Kext+off" from OSKext's loaded-kext summaries (name[64] uuid[16] address size ...), else the
// unslid-looking kernel address.
int frameName(char *buf, int n, uint64_t a) {
	if (gKextSummaries && *gKextSummaries) {
		auto h = *gKextSummaries;
		auto base = reinterpret_cast<const uint8_t *>(h + 1);
		for (uint32_t i = 0; i < h->num; i++) {
			auto e = base + i * h->entrySize;
			uint64_t addr = *reinterpret_cast<const uint64_t *>(e + 80), size = *reinterpret_cast<const uint64_t *>(e + 88);
			if (a >= addr && a < addr + size) {
				auto name = reinterpret_cast<const char *>(e);
				auto dot = strrchr(name, '.');
				return snprintf(buf, n, " %s+%llx", dot ? dot + 1 : name, a - addr);
			}
		}
	}
	return snprintf(buf, n, " %llx", a);
}

void lapicSnapAction(void *) {
	int c = gCpuNumber();
	if (c < 0 || c >= 64)
		return;
	auto rd = (*gLapicOps)->read;
	auto &s = gLapic[c];
	s.id = rd(0x02), s.tpr = rd(0x08), s.ppr = rd(0x0A);
	for (uint32_t i = 0; i < 8; i++)
		s.isr[i] = rd(0x10 + i), s.irr[i] = rd(0x20 + i);
	s.ef = s.ec = 0, s.ierFixed = false;
	for (auto &w : s.ier)
		w = 0;
	s.svr = rd(0x0F), s.tmr3 = rd(0x18 + 3);
	(*gLapicOps)->write(0x28, 0), s.esr = rd(0x28);  // ESR latches on write
	s.ext = gIsX2apic && !*gIsX2apic;
	if (s.ext) {
		s.ef = rd(0x40), s.ec = rd(0x41);
		if (s.ef & 1)
			for (uint32_t i = 0; i < 8; i++)
				s.ier[i] = rd(0x48 + i);
		if ((s.ef & 1) && (s.ec & 1) && s.ier[3] != ~0U && gIerFix) {
			for (uint32_t i = 0; i < 8; i++)
				(*gLapicOps)->write(0x48 + i, ~0U);
			s.ierFixed = true;
		}
	}
	if (c == 0) {
		// 10-25 16:40: the fp walk from here stops at hndl_allintrs → call_continuation (interrupt
		// frame), so "idle in hlt" was never proven. cpu_int_state (cpu_data +0x28, set by
		// hndl_allintrs) = the code our IPI interrupted: x86_saved_state_t flavor @0, ss_64 @0x10
		// (rbp +0x60, isf +0x90: trapno +0, rip +0x18, cs +0x20, rflags +0x28, rsp +0x30).
		auto &q = gInt0;
		q = {};
		uint64_t cd;
		asm volatile("mov %%gs:0, %0" : "=r"(cd));  // cpu_data.cpu_this
		auto cdp = reinterpret_cast<const uint8_t *>(cd);
		q.thread = *reinterpret_cast<const uint64_t *>(cdp + 0x10);
		q.intLevel = *reinterpret_cast<const int32_t *>(cdp + 0x54);
		q.preempt = *reinterpret_cast<const int32_t *>(cdp + 0x58);
		auto st = *reinterpret_cast<const uint8_t *const *>(cdp + 0x28);
		if (st && reinterpret_cast<uint64_t>(st) >= 0xffffff8000000000ULL) {
			auto ss = st + 0x10, isf = ss + 0x90;
			q.flavor = *reinterpret_cast<const uint32_t *>(st);
			q.trapno = *reinterpret_cast<const uint16_t *>(isf);
			q.rip = *reinterpret_cast<const uint64_t *>(isf + 0x18);
			q.cs = *reinterpret_cast<const uint64_t *>(isf + 0x20);
			q.rflags = *reinterpret_cast<const uint64_t *>(isf + 0x28);
			q.rsp = *reinterpret_cast<const uint64_t *>(isf + 0x30);
			uint64_t rbp = *reinterpret_cast<const uint64_t *>(ss + 0x60);
			q.ok = true;
			// Interrupted kernel stack: frames must stay inside [rsp, rsp + 64K) and grow upward.
			uint64_t lo = q.rsp;
			while ((q.cs & 3) == 0 && q.btLen < arrsize(q.bt) && !(rbp & 7) && rbp >= lo &&
			       rbp < q.rsp + 0x10000 && rbp >= 0xffffff8000000000ULL) {
				auto fp = reinterpret_cast<const uint64_t *>(rbp);
				if (fp[1] < 0xffffff8000000000ULL)
					break;
				q.bt[q.btLen++] = fp[1];
				lo = rbp + 16, rbp = fp[0];
			}
		}
	}
	s.done = true;
}

// Vector numbers set in a 256-bit ISR/IRR image, minus `skip` (the cross-call IPI 0xDE itself is
// always in service while the snapshot runs).
int vectorList(char *buf, int n, const uint32_t *bits, uint32_t skip = 0x100) {
	int k = 0;
	for (uint32_t v = 0; v < 256; v++)
		if (v != skip && (bits[v / 32] & (1U << (v % 32))))
			k += snprintf(buf + k, n - k, " %02x", v);
	return k ? k : snprintf(buf, n, " -");
}

// CPU 0 only, sent NOSYNC: EOI our 0xDE, 1 ms with interrupts on, record what it writes meanwhile.
void eoi0Action(void *) {
	if (gCpuNumber() != 0)
		return;
	auto &e = gEoi0;
	e.ppr0 = (*gLapicOps)->read(0x0A);
	(*gLapicOps)->write(0x0B, 0);  // EOI our 0xDE
	lapicRead(e.a);
	e.rp0 = mmioRead(0x10A0 + 0x83);
	e.t0 = mach_absolute_time();
	gEoi0Window = true;
	ml_set_interrupts_enabled(true);
	IODelay(1000);
	ml_set_interrupts_enabled(false);
	gEoi0Window = false;
	e.t1 = mach_absolute_time();
	lapicRead(e.b);
	e.rp1 = mmioRead(0x10A0 + 0x83);
	__atomic_store_n(&e.ok, true, __ATOMIC_RELEASE);
}

uint32_t eoi0Us(uint64_t t) {
	uint64_t ns = 0;
	if (t > gEoi0.t0)
		absolutetime_to_nanoseconds(t - gEoi0.t0, &ns);
	return static_cast<uint32_t>(ns / 1000);
}

// The caller does not wait in xnu (NOSYNC, so no NMIPI 250 ms later); it polls 50 ms itself. CPU 0
// still inside then → keep the record and panic at once (our stall panic prints the kept lines).
void eoi0Probe(const char *why) {
	static bool busy;
	if (busy)
		return;
	busy = true;
	gEoi0 = {};
	gEoi0Rec.n = 0;
	gMpCpusCall(1ULL, 2 /* NOSYNC */, eoi0Action, nullptr);
	uint32_t ms = 0;
	while (!__atomic_load_n(&gEoi0.ok, __ATOMIC_ACQUIRE) && ms < 50) {
		IODelay(1000);
		ms++;
	}
	auto &e = gEoi0;
	bool ok = __atomic_load_n(&e.ok, __ATOMIC_ACQUIRE);
	uint32_t n = gEoi0Rec.n;
	char line[800], ar[120], br[120];
	vectorList(ar, sizeof(ar), e.a.irr), vectorList(br, sizeof(br), e.b.irr);
	int k;
	if (ok)
		k = snprintf(line, sizeof(line), "eoi0 %s: in ipi ppr %x; after eoi ppr %x r%s; window %u us: ppr %x r%s; ih rptr %x -> %x; %u wr",
		             why, e.ppr0, e.a.ppr, ar, eoi0Us(e.t1), e.b.ppr, br, e.rp0, e.rp1, n);
	else
		k = snprintf(line, sizeof(line), "eoi0 %s: CPU 0 STILL IN after %u ms (t0 %s); after eoi ppr %x r%s; ih rptr %x now %x wptr %x; %u wr",
		             why, ms, e.t0 ? "set" : "NOT set", e.a.ppr, ar, e.rp0, mmioRead(0x10A0 + 0x83), mmioRead(0x10A0 + 0x84), n);
	uint32_t nf = n < arrsize(gEoi0Rec.first) ? n : arrsize(gEoi0Rec.first);
	k += snprintf(line + k, sizeof(line) - k, "; first");
	for (uint32_t i = 0; i < nf && k < static_cast<int>(sizeof(line)); i++)
		k += snprintf(line + k, sizeof(line) - k, " %x=%x@%u", gEoi0Rec.first[i].reg, gEoi0Rec.first[i].val, eoi0Us(gEoi0Rec.first[i].t));
	if (n > nf) {
		k += snprintf(line + k, sizeof(line) - k, "; last");
		uint32_t nl = n - nf < arrsize(gEoi0Rec.last) ? n - nf : arrsize(gEoi0Rec.last);
		for (uint32_t j = n - nl; j < n && k < static_cast<int>(sizeof(line)); j++) {
			auto &w = gEoi0Rec.last[j % arrsize(gEoi0Rec.last)];
			k += snprintf(line + k, sizeof(line) - k, " %x=%x@%u", w.reg, w.val, eoi0Us(w.t));
		}
	}
	panicKeep("%s", line);
	if (!ok && !rmbProbe())
		keepPanic();
	busy = false;
}

// One line per CPU that has anything besides the IPI in service or pending (CPU 0 always); with
// `keep` a compact copy goes to the panic text.
void lapicDump(const char *why, bool keep = false) {
	if (!gLapicOps || !*gLapicOps || !gMpCpusCall || !gCpuNumber) {
		LOG("lapic: %s: symbols missing", why);
		return;
	}
	for (auto &s : gLapic)
		s.done = false;
	uint64_t t0 = mach_absolute_time();
	uint32_t n = gMpCpusCall(~0ULL, 0 /* SYNC */, lapicSnapAction, nullptr);
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	LOG("lapic: %s: %u cpus answered in %llu us (caller cpu %d)", why, n, ns / 1000, gCpuNumber());
	char sum[600];
	int k = snprintf(sum, sizeof(sum), "lapic %s: %u cpus%s", why, n, gLapic[0].done ? "" : ", cpu 0 NO ANSWER");
	for (int c = 0; c < 64; c++) {
		auto &s = gLapic[c];
		if (!s.done)
			continue;
		bool any = false;
		for (uint32_t i = 0; i < 8; i++)
			any |= s.irr[i] || (s.isr[i] & ~(i == 6 ? 1U << 30 : 0U));  // 0xDE = isr[6] bit 30
		if (c && !any)
			continue;
		char isr[200], irr[200];
		vectorList(isr, sizeof(isr), s.isr, 0xDE);
		vectorList(irr, sizeof(irr), s.irr);
		LOG("lapic: cpu %d id %x tpr %x ppr %x isr%s irr%s", c, s.id, s.tpr, s.ppr, isr, irr);
		if (k < static_cast<int>(sizeof(sum)))
			k += snprintf(sum + k, sizeof(sum) - k, "; c%d t%x i%s r%s", c, s.tpr, isr, irr);
		if (c == 0 && k < static_cast<int>(sizeof(sum)))  // 10-25 16:20: ec 0 = IER off, ier all ffffffff
			k += snprintf(sum + k, sizeof(sum) - k, " svr %x esr %x tmr7 %x %s ef %x ec %x%s",
			              s.svr, s.esr, s.tmr3, s.ext ? "xapic" : "x2apic/unk", s.ef, s.ec, s.ierFixed ? " IER FIXED" : "");

	}
	if (keep)
		panicKeep("%s", sum);
	else
		LOG("lapic sum %s", sum);
	// After an IER fix: does CPU 0 now drain the stuck device vectors?
	if (gLapic[0].ierFixed) {
		IOSleep(50);
		for (auto &s : gLapic)
			s.done = false;
		gMpCpusCall(1ULL, 0, lapicSnapAction, nullptr);
		char irr[200];
		vectorList(irr, sizeof(irr), gLapic[0].irr);
		panicKeep("ierfix %s: cpu 0 irr 50 ms after:%s", why, irr);
	}
	if (gLapic[0].done) {
		auto &q = gInt0;
		char rip[100] = " ?", bt[700] = "";
		int b = 0;
		if (q.ok)
			frameName(rip, sizeof(rip), q.rip);
		for (uint32_t i = 0; i < q.btLen && b < static_cast<int>(sizeof(bt)); i++)
			b += frameName(bt + b, sizeof(bt) - b, q.bt[i]);
		char line[900];
		snprintf(line, sizeof(line), "int0 %s:%s rip%s cs %llx fl %llx IF %d trap %x rsp %llx; il %d pl %d thr %llx; bt%s",
		         why, q.ok ? "" : " NO int_state", rip, q.cs, q.rflags, static_cast<int>((q.rflags >> 9) & 1), q.trapno,
		         q.rsp, q.intLevel, q.preempt, q.thread, b ? bt : " -");
		LOG("lapic: %s (flavor %x)", line, q.flavor);  // 10-25 16:45: answered (idle hlt), log only
	}
	if (keep && !gEoi0Off)
		eoi0Probe(why);
}

// 10-25 16:20: every snapshot so far ran INSIDE our 0xDE IPI handler, so CPU 0's PPR outside a
// handler was never seen, and CPU 0 was always idle in hlt. A thread bound to CPU 0 reads the LAPIC
// with interrupts off (A = real PPR/ISR), then runs 1 ms with interrupts ON (B: does the core take
// 71-78 while running code?), and if they are still pending writes one EOI and runs 1 ms more (C).
void *(*gCpuToProcessor)(int);
void *(*gThreadBind)(void *);
int (*gThreadBlock)(void *);

struct Cpu0Probe {
	LapicSnap a, b, c;
	uint64_t cr8;
	int cpu;
	bool ifWas, eoi;
	volatile bool done;
} gCpu0;

void lapicRead(LapicSnap &s) {
	auto rd = (*gLapicOps)->read;
	s.tpr = rd(0x08), s.ppr = rd(0x0A);
	for (uint32_t i = 0; i < 8; i++)
		s.isr[i] = rd(0x10 + i), s.irr[i] = rd(0x20 + i);
}

bool devicePending(const LapicSnap &s) {
	for (uint32_t i = 1; i < 6; i++)  // vectors 0x20-0xBF
		if (s.irr[i])
			return true;
	return false;
}

void cpu0ProbeThread(void *, wait_result_t) {
	auto &p = gCpu0;
	gThreadBind(gCpuToProcessor(0));
	gThreadBlock(nullptr);  // THREAD_CONTINUE_NULL: come back on CPU 0
	p.cpu = gCpuNumber();
	if (p.cpu == 0) {
		p.ifWas = ml_set_interrupts_enabled(false);
		uint64_t cr8;
		asm volatile("mov %%cr8, %0" : "=r"(cr8));
		p.cr8 = cr8;
		lapicRead(p.a);
		ml_set_interrupts_enabled(true);
		IODelay(1000);
		ml_set_interrupts_enabled(false);
		lapicRead(p.b);
		if (devicePending(p.b)) {
			(*gLapicOps)->write(0x0B, 0);
			p.eoi = true;
			ml_set_interrupts_enabled(true);
			IODelay(1000);
			ml_set_interrupts_enabled(false);
			lapicRead(p.c);
		}
		ml_set_interrupts_enabled(p.ifWas);
	}
	gThreadBind(nullptr);
	p.done = true;
}

void cpu0Probe(const char *why) {
	if (!gCpuToProcessor || !gThreadBind || !gThreadBlock || !gLapicOps || !*gLapicOps) {
		LOG("t0: %s: symbols missing", why);
		return;
	}
	static bool busy;
	if (busy) {  // last probe thread still not back: keep its result slot
		panicKeep("t0 %s: previous probe thread never returned", why);
		return;
	}
	busy = true;
	gCpu0 = {};
	uint32_t rp0 = mmioRead(0x10A0 + 0x83);
	thread_t t;
	if (kernel_thread_start(cpu0ProbeThread, nullptr, &t) != KERN_SUCCESS) {
		busy = false;
		return;
	}
	thread_deallocate(t);
	uint32_t ms = 0;
	while (!gCpu0.done && ms < 2000)
		IOSleep(10), ms += 10;
	uint32_t rp1 = mmioRead(0x10A0 + 0x83);
	if (!gCpu0.done) {
		panicKeep("t0 %s: thread bound to cpu 0 did NOT run in 2 s; ih rptr %x -> %x", why, rp0, rp1);
		return;
	}
	busy = false;
	auto &p = gCpu0;
	char ai[120], ar[120], bi[120], br[120], ci[120], cr[120], c[300] = "";
	vectorList(ai, sizeof(ai), p.a.isr), vectorList(ar, sizeof(ar), p.a.irr);
	vectorList(bi, sizeof(bi), p.b.isr), vectorList(br, sizeof(br), p.b.irr);
	if (p.eoi) {
		vectorList(ci, sizeof(ci), p.c.isr), vectorList(cr, sizeof(cr), p.c.irr);
		snprintf(c, sizeof(c), " eoi+1ms: ppr %x i%s r%s;", p.c.ppr, ci, cr);
	}
	panicKeep("t0 %s: cpu %d in %u ms if %d cr8 %llx; A tpr %x ppr %x i%s r%s; 1ms IF=1: ppr %x i%s r%s;%s ih rptr %x -> %x",
	          why, p.cpu, ms, p.ifWas, p.cr8, p.a.tpr, p.a.ppr, ai, ar, p.b.ppr, bi, br, c, rp0, rp1);
}

// IH ring 0 as the driver sees it: MMIO rptr/wptr vs the wptr WRITEBACK in RAM (what Apple's IRQ
// manager reads to find new entries; stale writeback = rptr stuck with no IRQ problem at all), and
// the pending entries decoded (client, src id, ring, vmid, src data).
void ihSnapshot(const char *why) {
	constexpr uint32_t Oss = 0x10A0;
	uint32_t cntl = mmioRead(Oss + 0x80), rp = mmioRead(Oss + 0x83), wp = mmioRead(Oss + 0x84);
	uint64_t rb = (static_cast<uint64_t>(mmioRead(Oss + 0x82)) << 32 | mmioRead(Oss + 0x81)) << 8;
	uint64_t wb = static_cast<uint64_t>(mmioRead(Oss + 0x85)) << 32 | mmioRead(Oss + 0x86);
	bool sane = [](uint64_t a) { return a && a < (64ULL << 30); }(rb);
	uint32_t wbVal = wb && wb < (64ULL << 30) ? ml_phys_read_64(wb & ~3ULL) : 0xFFFFFFFF;
	uint32_t mask = (4U << ((cntl >> 1) & 0x1F)) - 1;  // RB_SIZE = log2(dwords)
	char ent[700];
	int k = 0;
	for (uint32_t off = rp & ~0x1FU, i = 0; sane && off != (wp & mask & ~0x1FU) && i < 8; off = (off + 32) & mask, i++) {
		uint32_t d[8];
		for (uint32_t j = 0; j < 8; j++)
			d[j] = ml_phys_read_64(rb + off + 4 * j);
		k += snprintf(ent + k, sizeof(ent) - k, " %x:c%x s%x r%x v%x d%x,%x", off, d[0] & 0xFF, (d[0] >> 8) & 0xFF,
		              (d[0] >> 16) & 0xFF, (d[0] >> 24) & 0xF, d[4], d[5]);
	}
	panicKeep("ih %s: cntl %x rptr %x wptr %x wb@%llx=%x;%s", why, cntl, rp, wp, wb, wbVal, k ? ent : " none");
}

// -rmbsubmitscan: same census, but user command buffers DO reach the GPU. User VMIDs get their page
// tables only when the first Metal client (login window) starts, ~5 s after the first WindowServer
// buffer, and the NVMe/xHCI die ~2 s later: so poll the user contexts every 50 ms for 90 s, scan a
// VMID the moment its base changes, and rescan the live ones every second.
void submitScanThread(void *, wait_result_t) {
	IOSleep(300);
	ptScan("+0.3 s after first submit");
	mmhubDump("+0.3 s");
	char irq[160];
	gpuIrqState(irq, sizeof(irq));
	LOG("irq: +0.3 s: %s", irq);
	lapicDump("+0.3 s baseline");
	char tg[600];
	pciIrqTargets(tg, sizeof(tg));
	LOG("targets: gpu %s; %s", irq, tg);  // 10-25 15:40: all MSIs → APIC 0, vectors 71-78
	ihSnapshot("+0.3 s");
	uint64_t seen[16] {};
	uint32_t lastRp = ~0U, lastWp = ~0U, stuck = 0, lapicDumps = 0, firstStuck = ~0U;
	for (uint32_t tick = 0; tick < 1800; tick++) {
		IOSleep(50);
		// Once a second: IH ring0 read/write pointers (does the GPU still post interrupts, does the
		// driver still consume them) + the GPU's INTx/MSI state.
		if (tick % 20 == 0) {
			uint32_t rp = mmioRead(0x10A0 + 0x83), wp = mmioRead(0x10A0 + 0x84);
			if (rp != lastRp && stuck >= 2)
				panicKeep("irq: rptr moved %x -> %x (wptr %x) after %u s stuck", lastRp, rp, wp, stuck);
			if (rp != lastRp || wp != lastWp || tick % 100 == 0) {
				char irq[160];
				gpuIrqState(irq, sizeof(irq));
				uint32_t fc, fe, fs;
				ihFlushStats(fc, fe, fs);
				LOG("irq: tick %u IH ring0 rptr %x wptr %x%s; flush %u calls %u entries %u stale; %s", tick, rp, wp,
				    wp & 1 ? " OVERFLOW" : "", fc, fe, fs, irq);
			}
			// Entries pending and rptr not moving for 2 s = driver stopped taking GPU interrupts:
			// snapshot the LAPICs then and 5 s later.
			stuck = rp == lastRp && (wp & ~1U) != rp ? stuck + 1 : 0;
			lastRp = rp, lastWp = wp;
			// Snapshots at the first 2 s stall, then 5 s and 10 s later whether or not rptr moved
			// (the stall panic comes ~15 s after the disk dies).
			if (stuck == 2 && lapicDumps == 0)
				firstStuck = tick;
			if (lapicDumps < 3 && firstStuck != ~0U && tick == firstStuck + lapicDumps * 100) {
				static const char *const names[] {"stall+0", "stall+5s", "stall+10s"};
				ihSnapshot(names[lapicDumps]);
				lapicDump(names[lapicDumps], true);
				// 10-25 16:40 t0 RESULT: a thread bound to cpu 0 never ran (2 s, still not at +5 s) → probe off.
				lapicDumps++;
			}
		}
		for (uint32_t v = 1; v < 16; v++) {
			uint64_t base = ptVmidBase(v);
			bool changed = base != seen[v];
			seen[v] = base;
			if (base && (changed || tick % 20 == 0)) {
				if (changed) {
					LOG("ptscan: vmid %u now live, base %llx (tick %u)", v, base, tick);
					mmhubDump("gc vmid live");
				}
				ptScanVmid(v, !changed);
			}
		}
	}
	LOG("ptscan: watch over");
}

uint64_t wrapAccelSubmitScan(uint64_t self, uint64_t desc) {
	static uint32_t submits;
	if (++submits <= 5)
		LOG("submitscan: user command buffer #%u (chan %llx)", submits, self);
	if (submits == 1) {
		ptScan("before first user command buffer");
		thread_t t;
		if (kernel_thread_start(submitScanThread, nullptr, &t) == KERN_SUCCESS)
			thread_deallocate(t);
	}
	return reinterpret_cast<uint64_t (*)(uint64_t, uint64_t)>(orgAccelSubmitCommands)(self, desc);
}

// Patch 0041 (-rmbgoplinear): the panel showed the compositor surface with the right horizontal
// positions but repeated lines and a flat colour below: HUBP0 keeps the GOP's linear request/swath/DET
// setup, while WindowServer's display surfaces come as 64KB_R_X (sw 27, 0040). Apple's DAL would
// recompute that setup for a tiled surface; our flip path does not. AMDHWAlignManager2::
// getPreferredSwizzleMode2 (be9957e) picks the swizzle for surfaces the kernel lays out; the input's
// flags (+0x4, ADDR2_SURFACE_FLAGS) bit 5 is "display", which Apple itself reads at +0x72. Return
// ADDR_SW_LINEAR (0) only for display surfaces, everything else untouched. Linear pitch for 1366 px
// 32 bpp aligned to 256 B is 1408 px, the same pitch HUBP0 already has. The flip then carries sw 0 and
// flipTiling() programs TILING_CONFIG SW_MODE 0 back (0040).
mach_vm_address_t orgPrefSwizzle;
volatile uint32_t gPrefSwzCalls, gPrefSwzForced;
uint64_t wrapPrefSwizzle(uint64_t self, uint64_t in) {
	auto r = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t)>(orgPrefSwizzle)(self, in);
	uint32_t c = OSIncrementAtomic(&gPrefSwzCalls) + 1;
	uint32_t flags = in ? *reinterpret_cast<const volatile uint32_t *>(in + 4) : 0;
	bool display = (flags & 0x20) != 0;
	if (c <= 30 || (display && gPrefSwzForced < 30))
		LOG("goplinear: getPreferredSwizzleMode2 #%u flags %x %s -> %u%s", c, flags, display ? "display" : "", static_cast<uint32_t>(r),
		    display && static_cast<uint32_t>(r) ? " forced to 0 (linear)" : "");
	if (display && static_cast<uint32_t>(r)) {
		OSIncrementAtomic(&gPrefSwzForced);
		return 0;
	}
	return r;
}

// Patch 0028b (-rmbgopfb only), measurement. AMDHWDisplay::getDisplayInfo(idx, b, b, fb, info) fills
// the _FRAMEBUFFER_INFO that set_display_mode_and_vram reserves from: +0 VRAM offset ("ATY,fb_offset"),
// +8 computed size, +0xc "ATY,fb_size". displayModeDidChange returning false makes IOAcceleratorFamily2
// panic (IOAccelDisplayMachine.cpp:345); the two 0028 boots lost the end of the log, so wait 3 s
// before passing the false on. It is not a forced accept: the panic happens all the same.
mach_vm_address_t orgGetDisplayInfo, orgDisplayModeDidChange;
uint64_t wrapGetDisplayInfo(uint64_t self, uint64_t idx, uint64_t b1, uint64_t b2, uint64_t fb, uint64_t info) {
	auto r = reinterpret_cast<Fn6>(orgGetDisplayInfo)(self, idx, b1, b2, fb, info);
	static uint32_t n;
	if (info && n++ < 12) {
		auto q = reinterpret_cast<const uint32_t *>(info);
		LOG("gopfb: getDisplayInfo(%u, %u, %u) = %u: info %08x_%08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", static_cast<uint32_t>(idx),
		    static_cast<uint32_t>(b1 & 0xff), static_cast<uint32_t>(b2 & 0xff), static_cast<uint32_t>(r & 0xff), q[1], q[0], q[2], q[3], q[4], q[5],
		    q[6], q[7], q[8], q[9], q[10], q[11]);
	}
	return r;
}
uint64_t wrapDisplayModeDidChange(uint64_t self, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
	auto r = reinterpret_cast<Fn6>(orgDisplayModeDidChange)(self, b, c, d, e, f);
	LOG("gopfb: AMDAccelDisplayMachine::displayModeDidChange = %u", static_cast<uint32_t>(r & 0xff));
	if (!(r & 0xff)) {
		LOG("gopfb: displayModeDidChange FALSE: IOAcceleratorFamily2 will panic; waiting 3 s so this log reaches the disk");
		IOSleep(3000);
	}
	return r;
}

// -rmbvmprobe (patch 0051): measurement only. Which step makes the GL fence page read-only?
// AMDAccelMemoryMap keeps the GPU VA at +0x98 (assignGPUVirtualAddress) and the map flags at
// +0x138 (bit4 read, bit5 write); the lower VM layer receives protection 0x10 read / 0x100 write
// plus 0x80 for an update. commitIntoGPUPageTable / updateGPUPageTable / mapVA / reportVmFault are
// hooked to keep a small ring of (VA, length, protection, VM flags), and when Apple reports a VM
// fault the record covering that VA is printed next to the PTE walk (vmProbeFault).
struct VmProbeRec {
	uint64_t task, va, len;
	uint32_t prot, vmflags, memflags, kind;
};
static mach_vm_address_t orgMemMapInit, orgCommitGpuPt, orgUpdateGpuPt, orgMapVA, orgReportVmFault;
static VmProbeRec gVmProbeRing[512];
static uint32_t gVmProbeRingN, gVmProbeLines;

static void vmProbeRemember(uint64_t task, uint64_t va, uint64_t len, uint32_t prot, uint32_t vmflags,
                            uint32_t memflags, uint32_t kind) {
	if (!va || len > 0x40000000ULL)
		return;
	gVmProbeRing[gVmProbeRingN++ & 511] = {task, va, len, prot, vmflags, memflags, kind};
}

// The failing page (0x4_0000_4000) sits at the very bottom of the per-task GPU VA window; log those
// mappings live instead of flooding the log with every buffer.
static bool vmProbeLow(uint64_t va) { return va >= 0x400000000ULL && va < 0x400020000ULL; }

static uint64_t wrapMemMapInit(uint64_t self, uint64_t accel, uint64_t task, uint64_t mem, uint64_t options) {
	using F = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
	auto r = reinterpret_cast<F>(orgMemMapInit)(self, accel, task, mem, options);
	if (gVmProbeLines < 60) {
		uint32_t flags = *reinterpret_cast<uint32_t *>(self + 0x138);
		gVmProbeLines++;
		LOG("vmprobe: map init %llx task %llx mem %llx options %llx -> %llx flags %x (read %u write %u) memflags %x",
			self, task, mem, options, r & 0xFF, flags, (flags >> 4) & 1, (flags >> 5) & 1,
			mem ? *reinterpret_cast<uint32_t *>(mem + 0xC) : 0u);
	}
	return r;
}

static void vmProbeMapCommon(uint64_t self, uint64_t extraProt, uint32_t kind) {
	uint32_t flags = *reinterpret_cast<uint32_t *>(self + 0x138);
	uint64_t task = q(self, 0x90), va = q(self, 0x98);
	uint32_t prot = ((flags & 0x10) | ((flags & 0x20) << 3)) | extraProt;
	vmProbeRemember(task, va, 0, prot, 0, 0, kind);
	if (vmProbeLow(va) && gVmProbeLines < 320) {
		gVmProbeLines++;
		LOG("vmprobe: %s %llx task %llx flags %x read %u write %u -> prot %x va %llx",
			kind == 3 ? "update" : "commit", self, task, flags, (flags >> 4) & 1, (flags >> 5) & 1, prot, va);
	}
}

static uint64_t wrapCommitGpuPt(uint64_t self) {
	using F = uint64_t (*)(uint64_t);
	auto r = reinterpret_cast<F>(orgCommitGpuPt)(self);
	if (r & 0xFF)
		vmProbeMapCommon(self, 0, 1);
	return r;
}

static uint64_t wrapUpdateGpuPt(uint64_t self) {
	using F = uint64_t (*)(uint64_t);
	auto r = reinterpret_cast<F>(orgUpdateGpuPt)(self);
	if (r & 0xFF)
		vmProbeMapCommon(self, 0x80, 3);
	return r;
}

static uint64_t wrapMapVA(uint64_t self, uint64_t va, uint64_t mem, uint64_t start, uint64_t len, uint64_t vmflags) {
	using F = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
	uint32_t memflags = mem ? *reinterpret_cast<uint32_t *>(mem + 0xC) : 0;
	vmProbeRemember(0, va, len, 0, static_cast<uint32_t>(vmflags), memflags, 2);
	if (vmProbeLow(va) && gVmProbeLines < 320) {
		gVmProbeLines++;
		LOG("vmprobe: mapVA %llx va %llx start %llx len %llx vmflags %llx (write %u) memflags %x",
			self, va, start, len, vmflags, (vmflags >> 3) & 1, memflags);
	}
	return reinterpret_cast<F>(orgMapVA)(self, va, mem, start, len, vmflags);
}

static void wrapReportVmFault(uint64_t self, uint64_t va, uint32_t vmid) {
	static const char *kinds[] = {"?", "commit", "mapVA", "update"};
	LOG("vmprobe: reportVmFault task %llx va %llx vmid %u", self, va, vmid);
	uint32_t n = gVmProbeRingN < 512 ? gVmProbeRingN : 512, shown = 0;
	for (uint32_t i = 0; i < n && shown < 12; i++) {
		auto &r = gVmProbeRing[(gVmProbeRingN - 1 - i) & 511];
		if (!r.va)
			continue;
		bool inside = va >= r.va && va < r.va + (r.len ? r.len : 0x1000);
		bool near = (r.va <= va && va - r.va < 0x20000) || (r.va > va && r.va - va < 0x20000);
		if (!inside && !near)
			continue;
		shown++;
		LOG("vmprobe:   fault page is %s %s: task %llx va %llx len %llx prot %x vmflags %llx memflags %x",
			inside ? "inside" : "near", kinds[r.kind & 3], r.task, r.va, r.len, r.prot, r.vmflags, r.memflags);
	}
	vmProbeFault(va, vmid, "reportVmFault");
	reinterpret_cast<void (*)(uint64_t, uint64_t, uint32_t)>(orgReportVmFault)(self, va, vmid);
}

#if defined(RMB_EXPERIMENTAL_VCN_FIRMWARE)
void vcnBackendAccelRoute(KernelPatcher &, size_t, mach_vm_address_t, size_t);
#endif
void probeRouteAccel(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
#if defined(RMB_EXPERIMENTAL_VCN_FIRMWARE)
	vcnBackendAccelRoute(patcher, index, address, size);
#endif
	gAccelBase = address;
	gKeepScanoutDcc = checkKernelArgument("-rmbscandcc");
	gGetHWChannelEngineRing = patcher.solveSymbol(index,
		"__ZN26AMDRadeonX6000_AMDHardware12getHWChannelE20_eAMD_HW_ENGINE_TYPE18_eAMD_HW_RING_TYPE", address, size);
	patcher.clearError();
	if (checkKernelArgument("-rmbibdump")) {  // patch 0029: measurement only
		// writePendingCommandInfoDiagnosisReport +0x305: leal 0x100(%r13),%r8d caps the IB dump of a
		// .gpuRestart report at 0x100 dwords; the code clamps to the buffer size right after (+0x317).
		auto fn = patcher.solveSymbol(index,
		    "__ZN30AMDRadeonX6000_AMDAccelChannel38writePendingCommandInfoDiagnosisReportERPcRjP18AMD_COMMAND_BUFFERP11IOAccelTask",
		    address, size);
		patcher.clearError();
		static const uint8_t want[] {0x45, 0x8d, 0x85, 0x00, 0x01, 0x00, 0x00};
		auto p = fn ? reinterpret_cast<uint8_t *>(fn + 0x305) : nullptr;
		if (!p || memcmp(p, want, sizeof(want))) {
			LOG("ibdump: writePendingCommandInfoDiagnosisReport %s, not patched", fn ? "bytes differ" : "not found");
		} else if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) {
			LOG("ibdump: kernel writing failed");
		} else {
			p[4] = 0x10;  // 0x100 -> 0x1000 dwords (0031; was 0x400 in 0029)
			MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
			LOG("ibdump: gpuRestart reports now dump up to 0x1000 IB dwords (was 0x100)");
		}
	}
	KernelPatcher::RouteRequest reqs[] {
		{"__ZN26AMDRadeonX6000_AMDHWMemory4initEP30AMDRadeonX6000_IAMDHWInterface", wrapHWMemInit, orgHWMemInit},
		{"__ZN26AMDRadeonX6000_AMDHWMemory12initVRAMInfoEv", wrapInitVRAMInfo, orgInitVRAMInfo},
		{"__ZN26AMDRadeonX6000_AMDHWMemory17enableAllocationsEv", wrapEnableAllocations, orgEnableAllocations},
		{"__ZN26AMDRadeonX6000_AMDHardware21setReservedVRAMOffsetEyy", wrapSetReservedVRAMOffset, orgSetReservedVRAMOffset},
		{"__ZN26AMDRadeonX6000_AMDHardware18updateHWInfoClocksEv", wrapUpdateHWInfoClocks, orgUpdateHWInfoClocks},
		{"__ZNK36AMDRadeonX6000_AMDAccelResourceAddr221shouldAllocScanoutDccEjjjj", wrapShouldAllocScanoutDcc, orgShouldAllocScanoutDcc},
		{"__ZN37AMDRadeonX6000_AMDGraphicsAccelerator9powerUpHWEv", wrap_AccelPowerUpHW, org_AccelPowerUpHW},
		{"__ZN32AMDRadeonX6000_AMDNavi23Hardware7powerUpEv", wrap_Navi23HwPowerUp, org_Navi23HwPowerUp},
		{"__ZN26AMDRadeonX6000_AMDHWMemory15setVirtualSpaceEP18IOMemoryDescriptor", wrap_HWMemSetVirtualSpace, org_HWMemSetVirtualSpace},
		{"__ZN32AMDRadeonX6000_AMDGFX10PM4Engine7doStartEb", wrap_PM4DoStart, org_PM4DoStart},
		{"__ZN30AMDRadeonX6000_AMDKIQHWChannel14submitKIQFrameEv", wrapSubmitKIQFrame, orgSubmitKIQFrame},
		{"__ZN32AMDRadeonX6000_AMDGFX10PM4Engine14initComputeMQDE18_eAMD_HW_RING_TYPE", wrap_PM4InitComputeMQD, org_PM4InitComputeMQD},
		{"__ZN32AMDRadeonX6000_AMDGFX10PM4Engine15initGraphicsMQDEv", wrap_PM4InitGraphicsMQD, org_PM4InitGraphicsMQD},
		{"__ZN35AMDRadeonX6000_AMDGFX10KIQHWChannel8startKIQEyyPK18AMD_PM4_QUEUE_SPECPj", wrapStartKIQ},
		{"__ZN35AMDRadeonX6000_AMDGFX10KIQHWChannel21submitMapQueuesPacketE18_eAMD_HW_RING_TYPEjyPK18AMD_PM4_QUEUE_SPECy", wrap_KIQMapQueues, org_KIQMapQueues},
		{"__ZN32AMDRadeonX6000_AMDGFX10PM4Engine18waitForActiveValueE18_eAMD_HW_RING_TYPEbb", wrap_PM4WaitForActive, org_PM4WaitForActive},
		{"__ZN26AMDRadeonX6000_AMDHWMemory17adjustVRAMAddressEy", wrapAdjustVRAMAddress},
		{"__ZN26AMDRadeonX6000_AMDHardware16powerUpHWEnginesEv", wrapPowerUpHWEngines},
		{"__ZN28AMDRadeonX6000_AMDRTHardware12getHWChannelE18_eAMD_CHANNEL_TYPE11SS_PRIORITYj", wrapRTGetHWChannel, orgRTGetHWChannel},
		{"__ZN26AMDRadeonX6000_AMDHardware14startHWEnginesEv", wrapStartHWEngines},
		{"__ZN33AMDRadeonX6000_AMDGFX10SDMAEngine5resetE18_eAMD_HW_RING_TYPEPj", wrapSdmaReset, orgSdmaReset},
		{"__ZN26AMDRadeonX6000_AMDHardware13resetHardwareEjPj", wrapResetHardware, orgResetHardware},
		{"__ZN31AMDRadeonX6000_AMDAccelResource15pageOnOffBufferEP13_UBM_SURFINFOS1_P16IOAccelMemoryMapS3_jP10_UBM_RECTLS5_", wrapPageOnOff, orgPageOnOff},
		{"__ZN35AMDRadeonX6000_AMDAtomicBlitManager9doStretchEP16_UBM_STRETCHINFOPK11ABM_OPTIONS", wrapUbmOp<&orgDoStretch, 'S'>, orgDoStretch},
		{"__ZN35AMDRadeonX6000_AMDAtomicBlitManager7doClearEP14_UBM_CLEARINFOPK11ABM_OPTIONS", wrapUbmOp<&orgDoClear, 'C'>, orgDoClear},
		{"__ZN35AMDRadeonX6000_AMDAtomicBlitManager8doExpandEP15_UBM_EXPANDINFOPK11ABM_OPTIONS", wrapUbmOp<&orgDoExpand, 'E'>, orgDoExpand},
	};
	route(patcher, index, address, size, reqs, arrsize(reqs));
	if (checkKernelArgument("-rmbvmprobe")) {  // patch 0051
		KernelPatcher::RouteRequest pr[] {
			{"__ZN32AMDRadeonX6000_AMDAccelMemoryMap4initEP22IOGraphicsAccelerator2P11IOAccelTaskP13IOAccelMemoryj",
			 wrapMemMapInit, orgMemMapInit},
			{"__ZN32AMDRadeonX6000_AMDAccelMemoryMap22commitIntoGPUPageTableEv", wrapCommitGpuPt, orgCommitGpuPt},
			{"__ZN32AMDRadeonX6000_AMDAccelMemoryMap18updateGPUPageTableEv", wrapUpdateGpuPt, orgUpdateGpuPt},
			{"__ZN29AMDRadeonX6000_AMDHWVMContext5mapVAEyP13IOAccelMemoryyyN24AMDRadeonX6000_IAMDHWVMM10VmMapFlagsE",
			 wrapMapVA, orgMapVA},
			{"__ZN27AMDRadeonX6000_AMDAccelTask13reportVmFaultEyj", wrapReportVmFault, orgReportVmFault},
		};
		route(patcher, index, address, size, pr, arrsize(pr));
		LOG("vmprobe: -rmbvmprobe armed: MemoryMap init/commit/update, mapVA, reportVmFault + PTE walk");

	}
	gWaveDump = checkKernelArgument("-rmbwavedump");  // patch 0034: measurement only
	if (gWaveDump)
		LOG("wavedump: live wave state (SQ_IND_INDEX/DATA) logged at GPU hangs");
	if (checkKernelArgument("-rmbhdpwatch")) {  // patch 0033: measurement only
		gCarveRead = true;
		KernelPatcher::RouteRequest hr[] {
			{"__ZN31AMDRadeonX6000_AMDGFX10HWMemory26programOrClearHDPRegistersEhyyyb", wrapProgramHDP, orgProgramHDP},
			{"__ZN31AMDRadeonX6000_AMDGFX10HWMemory7prepareEP31AMDRadeonX6000_AMDAccelResourceyyPy", wrapMemPrepare, orgMemPrepare},
			{"__ZN31AMDRadeonX6000_AMDGFX10HWMemory8completeEP31AMDRadeonX6000_AMDAccelResource", wrapMemComplete, orgMemComplete},
		};
		route(patcher, index, address, size, hr, arrsize(hr));
		LOG("hdpwatch: HDP window checks on, carve-out read by physical address past the BAR, shader dump at hangs");
	}
	if (checkKernelArgument("-rmbgopfb")) {  // patch 0028b: measurement only
		KernelPatcher::RouteRequest gr[] {
			{"__ZN27AMDRadeonX6000_AMDHWDisplay14getDisplayInfoEjbbPvP17_FRAMEBUFFER_INFO", wrapGetDisplayInfo, orgGetDisplayInfo},
			{"__ZN37AMDRadeonX6000_AMDAccelDisplayMachine20displayModeDidChangeEv", wrapDisplayModeDidChange, orgDisplayModeDidChange},
		};
		route(patcher, index, address, size, gr, arrsize(gr));
	}
	if (checkKernelArgument("-rmbgoplinear")) {  // patch 0041
		KernelPatcher::RouteRequest lr {"__ZN33AMDRadeonX6000_AMDHWAlignManager224getPreferredSwizzleMode2EP33_ADDR2_COMPUTE_SURFACE_INFO_INPUT",
			wrapPrefSwizzle, orgPrefSwizzle};
		route(patcher, index, address, size, &lr, 1);
		LOG("goplinear: display surfaces laid out linear (getPreferredSwizzleMode2 routed: %s)", orgPrefSwizzle ? "yes" : "NO");
	}
	if (checkKernelArgument("-rmbnosubmit")) {
		KernelPatcher::RouteRequest req {"__ZN30AMDRadeonX6000_AMDAccelChannel14submitCommandsEP24IOAccelCommandDescriptor",
			wrapAccelSubmitCommands, orgAccelSubmitCommands};
		route(patcher, index, address, size, &req, 1);
		LOG("nosubmit: user command submission DISABLED");
	} else if (checkKernelArgument("-rmbsubmitscan")) {
		KernelPatcher::RouteRequest req {"__ZN30AMDRadeonX6000_AMDAccelChannel14submitCommandsEP24IOAccelCommandDescriptor",
			wrapAccelSubmitScan, orgAccelSubmitCommands};
		route(patcher, index, address, size, &req, 1);
		gLapicOps = reinterpret_cast<LapicOps **>(patcher.solveSymbol(KernelPatcher::KernelID, "_lapic_ops"));
		gMpCpusCall = reinterpret_cast<decltype(gMpCpusCall)>(patcher.solveSymbol(KernelPatcher::KernelID, "_mp_cpus_call"));
		gCpuNumber = reinterpret_cast<decltype(gCpuNumber)>(patcher.solveSymbol(KernelPatcher::KernelID, "_cpu_number"));
		gIsX2apic = reinterpret_cast<int *>(patcher.solveSymbol(KernelPatcher::KernelID, "_is_x2apic"));
		gIerFix = !checkKernelArgument("-rmbnoierfix");
		gEoi0Off = checkKernelArgument("-rmbnoeoi0");
		patcher.clearError();
		gCpuToProcessor = reinterpret_cast<decltype(gCpuToProcessor)>(patcher.solveSymbol(KernelPatcher::KernelID, "_cpu_to_processor"));
		gThreadBind = reinterpret_cast<decltype(gThreadBind)>(patcher.solveSymbol(KernelPatcher::KernelID, "_thread_bind"));
		gThreadBlock = reinterpret_cast<decltype(gThreadBlock)>(patcher.solveSymbol(KernelPatcher::KernelID, "_thread_block"));
		patcher.clearError();
		gKextSummaries = reinterpret_cast<KextSummaryHeader **>(patcher.solveSymbol(KernelPatcher::KernelID, "_gLoadedKextSummaries"));
		patcher.clearError();
		LOG("submitscan: page-table census around the first user command buffer");
	}
	LOG("accel probes installed");
	orphanRouteAccel(patcher, index, address, size);  // v44: deallocPhysical counter
}
