//
//  SMU shim. HWLibs' SMU SWIP only knows SMU 9.0/11.0 (dGPU PowerPlay, VBIOS pptables). The 680M
//  has SMU 13.0.1, which already runs and manages clocks/power on its own. We replace the SWIP
//  entry points: init succeeds, the ops table is logging stubs that report success, and we send
//  the few PMFW messages that matter ourselves (message IDs: Linux smu_v13_0_1_ppsmc.h, MIT).
//

#include "rmb.hpp"
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>

namespace {

// MP1 mailbox (Linux smu_v13_0_set_smu_mailbox_registers): MP1 seg0 0x16000 + C2PMSG_66/82/90.
constexpr uint32_t MP1Base = 0x16000;
constexpr uint32_t RegMsg = MP1Base + 0x282, RegArg = MP1Base + 0x292, RegResp = MP1Base + 0x29a;

enum : uint32_t {
	PPSMC_MSG_TestMessage = 0x01,
	PPSMC_MSG_GetSmuVersion = 0x02,
	PPSMC_MSG_GetDriverIfVersion = 0x03, // smu_v13_0_1_ppsmc.h
	PPSMC_MSG_GfxDeviceDriverReset = 0x11,
	PPSMC_MSG_DisallowGfxOff = 0x1A,
	// Patch 0035 (-rmbsmuclk): read-only queries, smu_v13_0_1_ppsmc.h:67-68 (SMU 13.0.8 = yellow_carp_ppt.c,
	// amdgpu_smu.c:689-692). They return the current clock in MHz in the argument; they change nothing.
	PPSMC_MSG_GetGfxclkFrequency = 0x17,
	PPSMC_MSG_GetFclkFrequency = 0x18,
	// Patch 0036 (-rmbgfxrange, EXPERIMENT, not what Linux does at boot): Linux only sends the GFX range
	// (SetHardMinGfxClk/SetSoftMaxGfxClk, yellow_carp_ppt.c:947-990) when the DPM level changes, and only
	// if GetEnabledSmuFeatures (0x12, arg 0 = low 32 bits) has FEATURE_GFX_DPM_BIT 19 (smu_cmn.c:690-701,
	// smu_v13_0_1_pmfw.h:54). Here: read the mask, and only with bit 19 send SetSoftMaxGfxClk(1900 MHz,
	// the 610M published max) to lift a possibly low default cap. No hard min. Argument in MHz.
	PPSMC_MSG_GetEnabledSmuFeatures = 0x12,
	PPSMC_MSG_SetSoftMaxGfxClk = 0x1B,
	PPSMC_MSG_SetHardMinGfxClk = 0x1C,
	// Linux vcn_v3_0_start() calls amdgpu_dpm_enable_vcn(true) before the
	// static or DPG start; smu_v13_0_1_ppsmc.h defines these at 0x06/0x07.
	PPSMC_MSG_PowerDownVcn = 0x06,
	PPSMC_MSG_PowerUpVcn = 0x07,
};
bool gSmuClk, gSmuClkWatch, gGfxRange;
volatile bool gSmuWatchStop;  // patch 0036: set by the power handler before shutdown/restart/sleep
IOLock *gSmuLock;  // patch 0036: the watch thread and the hang path share the MP1 mailbox
bool gSmuIfProbe, gSmuRoutesReady, gSmuIfProbeAttempted;

// Caller holds the mailbox lock whenever one is installed.
void writeMessage(uint32_t msg, uint32_t arg) {
	mmioWrite(RegResp, 0);
	mmioWrite(RegArg, arg);
	mmioWrite(RegMsg, msg);
}

bool waitResp(uint32_t &resp, int ms = 1000) {
	for (int i = 0; i < ms * 100; i++) {
		resp = mmioRead(RegResp);
		if (resp)
			return true;
		IODelay(10);
	}
	return false;
}

// Returns the PMFW response (1 = OK); the result argument is read back into arg.
uint32_t sendMsg(uint32_t msg, uint32_t &arg, int ms = 1000) {
	uint32_t resp;
	// Stage 2 (and stage 3 until its preflight passes) sends nothing that changes state. Armed stage 3
	// adds DisallowGfxOff, and the MODE2 reset only with -rmbmode2.
	uint32_t stage = rmbStage();
	bool armed = stage == 3 && rmbStage3Armed();
	bool allowed = msg == PPSMC_MSG_GetSmuVersion || (armed && msg == PPSMC_MSG_DisallowGfxOff) ||
	               (armed && gSmuClk && (msg == PPSMC_MSG_GetGfxclkFrequency || msg == PPSMC_MSG_GetFclkFrequency)) ||
	               (armed && gGfxRange && (msg == PPSMC_MSG_GetEnabledSmuFeatures || msg == PPSMC_MSG_SetSoftMaxGfxClk)) ||
	               (armed && checkKernelArgument("-rmbvcnpsptest") && checkKernelArgument("-rmbvcnbackend") &&
	                (msg == PPSMC_MSG_PowerUpVcn || msg == PPSMC_MSG_PowerDownVcn)) ||
	               (armed && msg == PPSMC_MSG_GfxDeviceDriverReset && checkKernelArgument("-rmbmode2"));
	if ((stage == 2 || stage == 3) && !allowed) {
		LOG("smu: stage %u, msg %#x not sent", stage, msg);
		return 0;
	}
	if (gSmuLock)
		IOLockLock(gSmuLock);
	uint32_t ret = 0;
	if (!waitResp(resp, ms)) {
		LOG("smu: mailbox busy before msg %#x", msg);
	} else {
		writeMessage(msg, arg);
		if (!waitResp(resp, ms)) {
			LOG("smu: msg %#x timed out after %d ms", msg, ms);
		} else {
			arg = mmioRead(RegArg);
			ret = resp;
		}
	}
	if (gSmuLock)
		IOLockUnlock(gSmuLock);
	return ret;
}

// Patch 0036 (-rmbsmuclkwatch): GFXCLK/FCLK every 2 s for the whole boot; a line only when a value
// changes, plus a min/max summary every 60 s. Read-only queries (0x17/0x18), same as patch 0035.
void smuClockWatch(void *, wait_result_t) {
	uint32_t lastG = ~0u, lastF = ~0u, minG = ~0u, maxG = 0, minF = ~0u, maxF = 0;
	for (uint32_t tick = 1;; tick++) {
		IOSleep(2000);
		if (gSmuWatchStop) {
			LOG("smuclk watch: stopped (power event)");
			return;
		}
		uint32_t g = 0, f = 0;
		uint32_t rg = sendMsg(PPSMC_MSG_GetGfxclkFrequency, g, 100), rf = sendMsg(PPSMC_MSG_GetFclkFrequency, f, 100);
		if (rg != 1 || rf != 1) {
			LOG("smuclk watch: resp %u/%u, stopping", rg, rf);
			return;
		}
		if (g != lastG || f != lastF)
			LOG("smuclk watch t+%us: GFXCLK %u MHz, FCLK %u MHz", tick * 2, g, f);
		lastG = g, lastF = f;
		if (g < minG) minG = g;
		if (g > maxG) maxG = g;
		if (f < minF) minF = f;
		if (f > maxF) maxF = f;
		if (tick % 30 == 0)
			LOG("smuclk watch t+%us summary: GFXCLK %u..%u MHz, FCLK %u..%u MHz", tick * 2, minG, maxG, minF, maxF);
	}
}

uint8_t gContext[0x100];  // opaque handle handed back to TTL
uint32_t gPmfwResp, gPmfwVersion;  // what GetSmuVersion returned at this boot (stage 3 preflight)

bool setProbeNumber(OSDictionary *result, const char *key, uint64_t value, unsigned bits) {
	auto number = OSNumber::withNumber(value, bits);
	if (!number)
		return false;
	bool ok = result->setObject(key, number);
	number->release();
	return ok;
}

void probeSmuInterface() {
	if (!gSmuIfProbe || __atomic_exchange_n(&gSmuIfProbeAttempted, true, __ATOMIC_RELAXED))
		return;

	// Only called after the Mendocino preflight and before Apple's ttl_hw_init.
	constexpr uint32_t ExpectedIf = 4; // smu13_driver_if_yellow_carp.h
	constexpr uint64_t TimeoutNs = 10'000'000;
	const char *status = "SkippedNoExclusion";
	uint32_t response = 0, version = 0;
	uint64_t duration = 0;
	bool sent = false, validVersion = false;
	if (gSmuRoutesReady && gSmuLock) {
		if (!IOLockTryLock(gSmuLock)) {
			status = "SkippedLockBusy";
		} else {
			response = mmioRead(RegResp);
			status = "SkippedMailboxNotReady";
			if (response == 1) {
				uint64_t budget;
				nanoseconds_to_absolutetime(TimeoutNs, &budget);
				const auto start = mach_absolute_time();
				writeMessage(PPSMC_MSG_GetDriverIfVersion, 0);
				sent = true;
				response = 0;
				while (mach_absolute_time() - start < budget) {
					response = mmioRead(RegResp);
					if (response)
						break;
					IODelay(10);
				}
				if (response == 1) {
					version = mmioRead(RegArg);
					validVersion = version != 0xFFFFFFFF;
					status = !validVersion ? "InvalidArgument" : (version == ExpectedIf ? "Match" : "Mismatch");
				} else {
					status = !response ? "Timeout" : (response == 0xFFFFFFFF ? "InvalidResponse" : "FirmwareRejected");
				}
				absolutetime_to_nanoseconds(mach_absolute_time() - start, &duration);
			}
			IOLockUnlock(gSmuLock);
		}
	}

	char versionText[16] = "unavailable";
	if (validVersion)
		snprintf(versionText, sizeof(versionText), "%u", version);
	LOG("smu-if: PMFW %u.%u.%u, driver-if %s expected %u, status %s response %#x sent %u duration %llu ns",
	    (gPmfwVersion >> 16) & 0xFF, (gPmfwVersion >> 8) & 0xFF, gPmfwVersion & 0xFF,
	    versionText, ExpectedIf, status, response,
	    static_cast<unsigned>(sent), duration);
	auto result = OSDictionary::withCapacity(7);
	auto statusString = OSString::withCString(status);
	bool published = result && statusString && result->setObject("ResponseStatus", statusString) &&
	                 setProbeNumber(result, "PMFWVersion", gPmfwVersion, 32) &&
	                 setProbeNumber(result, "ExpectedInterfaceVersion", ExpectedIf, 32) &&
	                 setProbeNumber(result, "RawResponse", response, 32) &&
	                 setProbeNumber(result, "QueryDurationNs", duration, 64) &&
	                 setProbeNumber(result, "CommandSent", sent, 8) &&
	                 (!validVersion || setProbeNumber(result, "DriverInterfaceVersion", version, 32)) &&
	                 publishSmuIfProbe(result);
	if (statusString)
		statusString->release();
	if (result)
		result->release();
	if (!published)
		LOG("smu-if: could not publish result in IORegistry");
}

const char *const opNames[] {
	"event_notify", "full_asic_reset", "per_engine_reset", "pp_table_control", "overdrive_control",
	"fan_control", "thermal_control", "fullscreen_event", "dpm_control", "power_control",
	"ips_control", "azalia_control", "ulv_control", "gfx_off_control", "system_features_control",
	"i2c_control", "power_feature_caps", "pm_log", "query_ras_status", "notify_number_of_displays",
	"push_to_stb",
};
constexpr size_t OpCount = arrsize(opNames);

// Op argument shapes vary (some take an enum/int, not a struct pointer), so log raw values only.
template <size_t I>
uint64_t opStub(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t, uint64_t) {
	LOG("smu op %s(%llx, %llx, %llx, %llx)", opNames[I], a, b, c, d);
	return 0;
}

#define OPS4(n) opStub<n>, opStub<n + 1>, opStub<n + 2>, opStub<n + 3>
const Fn6 ops[] {OPS4(0), OPS4(4), OPS4(8), OPS4(12), OPS4(16), opStub<20>};
static_assert(arrsize(ops) == OpCount, "one stub per op");

uint64_t smuSwInit(uint64_t in, uint64_t out, uint64_t, uint64_t, uint64_t, uint64_t) {
	auto i = reinterpret_cast<uint32_t *>(in);
	auto o = reinterpret_cast<uint8_t *>(out);
	if (!i || !o || i[0] != 0x2c0 || *reinterpret_cast<uint32_t *>(o) != 0x50) {
		LOG("smu_sw_init: unexpected structs");
		return 1;
	}
	*reinterpret_cast<void **>(o + 0x8) = gContext;

	uint32_t arg = 0;
	auto resp = sendMsg(PPSMC_MSG_GetSmuVersion, arg);
	LOG("smu_sw_init: PMFW version %u.%u.%u (resp %u)", (arg >> 16) & 0xFF, (arg >> 8) & 0xFF, arg & 0xFF, resp);
	gPmfwResp = resp, gPmfwVersion = arg;
	if (rmbStage() == 2 || rmbStage() == 3) {  // no engine halt, no MODE2 reset: nothing that changes state is sent
		LOG("smu_sw_init: stage %u, only GetSmuVersion was sent", rmbStage());  // stage 3: see smuStage3BeforeHwInit
		return 0;
	}

	// The APU keeps GC/SDMA/CP state across VM runs (and from the host driver): active HQDs, a wedged
	// KIQ, latched errors. Reset the GFX engines the way Linux does on Rembrandt (yellow_carp_mode2_reset)
	// before PSP/RLC bring-up reloads their firmware. PSP and PMFW keep running.
	constexpr uint32_t GrbmStatus = 0x1260 + 0x0da4, MecIp = 0x1260 + 0x0f48;
	LOG("smu_sw_init: before MODE2 reset: GRBM_STATUS %x MEC1 IP %x", mmioRead(GrbmStatus), mmioRead(MecIp));
	// A previous VM run leaves the CP/SDMA running (restart1: GRBM a0003028, MEC1 IP 453); PMFW then
	// never finishes MODE2 and the PSP ignores every ring command afterwards. Halt them first.
	if (!checkKernelArgument("-rmbnohalt"))
		haltGfxEngines("before MODE2");
	if (checkKernelArgument("-rmbnomode2")) {  // experiment: rely on the previous run's exit MODE2
		LOG("smu_sw_init: MODE2 skipped (-rmbnomode2)");
		return 0;
	}
	arg = 2;  // SMU_RESET_MODE_2
	resp = sendMsg(PPSMC_MSG_GfxDeviceDriverReset, arg, 5000);
	IOSleep(100);
	LOG("smu_sw_init: MODE2 reset resp %u; GRBM_STATUS %x MEC1 IP %x", resp, mmioRead(GrbmStatus), mmioRead(MecIp));
	return 0;
}

uint64_t smuHwInit(uint64_t handle, uint64_t in, uint64_t out, uint64_t, uint64_t, uint64_t) {
	if (!handle || !in || !out)
		return 1;
	if (rmbStage() == 2 || (rmbStage() == 3 && !rmbStage3Armed())) {
		LOG("stage %u: smu_hw_init BLOCKED, returning 1, nothing sent", rmbStage());
		return 1;
	}
	// Keep GFX powered while the PSP/RLC/GC bring-up below us pokes its registers.
	uint32_t arg = 0;
	LOG("smu_hw_init: DisallowGfxOff resp %u", sendMsg(PPSMC_MSG_DisallowGfxOff, arg));
	if (gSmuClk)
		smuClockLog("smu_hw_init");
	static bool smu0036Started;
	if (gGfxRange && !smu0036Started) {  // patch 0036 experiment (see the enum comment)
		uint32_t feat = 0;
		uint32_t rf = sendMsg(PPSMC_MSG_GetEnabledSmuFeatures, feat);
		bool gfxDpm = rf == 1 && (feat & (1u << 19));
		LOG("gfxrange smu_hw_init: GetEnabledSmuFeatures resp %u mask %08x, GFX_DPM (bit 19) %s", rf, feat, gfxDpm ? "on" : "off");
		if (gfxDpm) {
			uint32_t mx = 1900;
			LOG("gfxrange smu_hw_init: SetSoftMaxGfxClk 1900 resp %u (arg back %u)", sendMsg(PPSMC_MSG_SetSoftMaxGfxClk, mx), mx);
			if (gSmuClk)
				smuClockLog("after gfxrange");
		} else {
			LOG("gfxrange smu_hw_init: GFX DPM off or unknown, nothing sent");
		}
	}
	if (gSmuClkWatch && !smu0036Started) {
		thread_t t;
		if (kernel_thread_start(smuClockWatch, nullptr, &t) == KERN_SUCCESS)
			thread_deallocate(t);
		LOG("smuclk watch: started (every 2 s)");
	}
	smu0036Started = true;
	applyGcGolden();
	startGoldenGuard();
	if (rmbStage() == 3)  // headless: the DMCUB the firmware started keeps running, nobody touches it
		LOG("smu_hw_init: stage 3, DMUB poller not started");
	else
		dmubPollerStart();

	auto table = reinterpret_cast<Fn6 *>(out + 0x8);  // smu_hw_init fills out+0x8..0xa8
	for (size_t i = 0; i < OpCount; i++)
		table[i] = ops[i];
	return 0;
}

uint64_t smuHwExit(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	LOG("smu_hw_exit");
	return 0;
}

uint64_t smuSwExit(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
	LOG("smu_sw_exit");
	return 0;
}

}  // namespace

// Patch 0035 (-rmbsmuclk): what the PMFW says the GFX and fabric clocks are right now (MHz).
void smuClockLog(const char *why) {
	if (!gSmuClk)
		return;
	uint32_t g = 0, f = 0;
	uint32_t rg = sendMsg(PPSMC_MSG_GetGfxclkFrequency, g, 100), rf = sendMsg(PPSMC_MSG_GetFclkFrequency, f, 100);
	LOG("smuclk %s: GFXCLK %u MHz (resp %u), FCLK %u MHz (resp %u)", why, g, rg, f, rf);
}

void smuWatchStop() { gSmuWatchStop = true; }  // patch 0036, called by powerHandler

void smuClockInit() {
	gSmuClkWatch = checkKernelArgument("-rmbsmuclkwatch");  // patch 0036
	gGfxRange = checkKernelArgument("-rmbgfxrange");        // patch 0036
	gSmuClk = checkKernelArgument("-rmbsmuclk") || gSmuClkWatch;
	gSmuIfProbe = rmbStage() == 3 && checkKernelArgument("-rmbsmuifprobe");
	if ((gSmuClk || gGfxRange || gSmuIfProbe) && !gSmuLock) {
		gSmuLock = IOLockAlloc();
		if (!gSmuLock)
			LOG("smu: IOLockAlloc failed, mailbox runs without a lock");
	}
}

// Stop the command processors and SDMA the way Linux gfx/sdma hw_fini do (cp_enable/sdma_enable
// false), then wait for the GUI to go idle.
void haltGfxEngines(const char *why) {
	constexpr uint32_t GC0 = 0x1260;
	constexpr uint32_t GrbmStatus = GC0 + 0x0da4, MecCntl = GC0 + 0x0f55, MeCntl = GC0 + 0x0f56,
	                   Sdma0F32Cntl = GC0 + 0x002a;
	auto before = mmioRead(GrbmStatus);
	mmioWrite(MecCntl, (1u << 30) | (1u << 28));                              // MEC_ME1/ME2_HALT
	mmioWrite(MeCntl, mmioRead(MeCntl) | (1u << 28) | (1u << 26) | (1u << 24));  // ME/PFP/CE_HALT
	mmioWrite(Sdma0F32Cntl, mmioRead(Sdma0F32Cntl) | 1);                         // HALT
	int ms = 0;
	while ((mmioRead(GrbmStatus) & (1u << 31)) && ms < 200) {
		IODelay(1000);
		ms++;
	}
	LOG("halt %s: GRBM_STATUS %x -> %x after %d ms, MEC_CNTL %x ME_CNTL %x SDMA0_F32_CNTL %x", why, before,
	    mmioRead(GrbmStatus), ms, mmioRead(MecCntl), mmioRead(MeCntl), mmioRead(Sdma0F32Cntl));
}

// Linux resets the APU's GFX (yellow_carp_mode2_reset) only after psp_suspend; doing it at the next
// VM start instead finds the CP running again (QEMU's device reset clears our halt) and PMFW never
// answers (restart2). Called at guest shutdown after the PSP teardown (-rmbnoexitreset: don't).
void smuExitReset(const char *tag) {
	if (checkKernelArgument("-rmbnoexitreset"))
		return;
	uint32_t arg = 2;  // SMU_RESET_MODE_2
	auto resp = sendMsg(PPSMC_MSG_GfxDeviceDriverReset, arg, 5000);
	IOSleep(100);
	LOG("%s: MODE2 reset resp %u; GRBM_STATUS %x MEC1 IP %x, SMU resp now %x", tag, resp,
	    mmioRead(0x1260 + 0x0da4), mmioRead(0x1260 + 0x0f48), mmioRead(RegResp));
}

// Stage 3 preflight: did the PMFW answer GetSmuVersion at this boot?
bool smuPmfwOk() { return gPmfwResp == 1 && gPmfwVersion && gPmfwVersion != 0xFFFFFFFF; }

// Stage 3, right after the preflight passed and before Apple's ttl_hw_init: what smu_sw_init does at
// stage 0. The engine halt as upstream (-rmbnohalt skips it); the MODE2 reset only with -rmbmode2
// (sendMsg refuses it otherwise): on a cold bare-metal boot nothing of ours ran before, and
// upstream's own bare-metal configuration boots with -rmbnomode2.
void smuStage3BeforeHwInit() {
	probeSmuInterface();
	constexpr uint32_t GrbmStatus = 0x1260 + 0x0da4, MecIp = 0x1260 + 0x0f48;
	constexpr uint32_t RlcCntl = 0xA000 + 0x4c00, RlcStat = 0xA000 + 0x4c04, RlcBoot = 0xA000 + 0x4e8d;
	LOG("stage 3: before hw init: GRBM_STATUS %x MEC1 IP %x RLC_CNTL %x RLC_STAT %x BOOTLOAD %x",
	    mmioRead(GrbmStatus), mmioRead(MecIp), mmioRead(RlcCntl), mmioRead(RlcStat), mmioRead(RlcBoot));
	// Disallow GFXOFF before haltGfxEngines / gvm_hw_init / psp_hw_init (AUTOLOAD_RLC), because
	// smu_hw_init runs *after* psp_hw_init in TlsHwInit and GC/RLC writes/autoload fail while GFX is off.
	if (!checkKernelArgument("-rmbnogfxoffpre")) {
		uint32_t arg = 0;
		auto resp = sendMsg(PPSMC_MSG_DisallowGfxOff, arg);
		LOG("stage 3: pre-hw DisallowGfxOff resp %u; GRBM_STATUS %x RLC_CNTL %x RLC_STAT %x BOOTLOAD %x",
		    resp, mmioRead(GrbmStatus), mmioRead(RlcCntl), mmioRead(RlcStat), mmioRead(RlcBoot));
	}
	if (!checkKernelArgument("-rmbnohalt"))
		haltGfxEngines("before hw init");
	if (!checkKernelArgument("-rmbmode2")) {
		LOG("stage 3: MODE2 reset not sent (needs -rmbmode2)");
		return;
	}
	uint32_t arg = 2;  // SMU_RESET_MODE_2
	auto resp = sendMsg(PPSMC_MSG_GfxDeviceDriverReset, arg, 5000);
	IOSleep(100);
	LOG("stage 3: MODE2 reset resp %u; GRBM_STATUS %x MEC1 IP %x RLC_CNTL %x RLC_STAT %x BOOTLOAD %x",
	    resp, mmioRead(GrbmStatus), mmioRead(MecIp), mmioRead(RlcCntl), mmioRead(RlcStat), mmioRead(RlcBoot));
}

// Linux powers VCN through PMFW before both static and DPG start. Do the same
// once per boot; the native path still owns clocks, resets and PSP loading.
bool smuVcnPower() {
	static bool powered;
	if (__atomic_load_n(&powered, __ATOMIC_ACQUIRE))
		return true;
	if (rmbStage() != 3 || !rmbStage3Armed())
		return false;
	for (int attempt = 0; attempt < 2; attempt++) {
		uint32_t arg = 0;
		uint32_t resp = sendMsg(PPSMC_MSG_PowerUpVcn, arg, 1000);
		if (resp == 1) {
			__atomic_store_n(&powered, true, __ATOMIC_RELEASE);
			LOG("smu: VCN power up accepted by PMFW");
			return true;
		}
		LOG("smu: VCN power up response %#x (attempt %d)", resp, attempt + 1);
		IOSleep(1);
	}
	return false;
}

void smuRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	smuClockInit();  // patch 0035
	KernelPatcher::RouteRequest requests[] {
		{"_smu_sw_init", smuSwInit},
		{"_smu_hw_init", smuHwInit},
		{"_smu_hw_exit", smuHwExit},
		{"_smu_sw_exit", smuSwExit},
	};
	gSmuRoutesReady = patcher.routeMultiple(index, requests, address, size);
	if (!gSmuRoutesReady)
		LOG("smu: failed to route SWIP entry points (err %d)", patcher.getError());
	else
		LOG("smu: SWIP entry points replaced");
	patcher.clearError();
}
