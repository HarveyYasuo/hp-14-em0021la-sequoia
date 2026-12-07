#include "MendocinoPowerManagement.hpp"
#include "../../MendocinoTelemetry/Shared/MendocinoCpu.h"
#include <sys/systm.h>

#include <stddef.h>

static_assert(PM_DISPATCH_VERSION == 102, "Unexpected XNU pmDispatch ABI version");
static_assert(sizeof(pmDispatch_t) == 29 * sizeof(void *), "pmDispatch_t size mismatch");
static_assert(offsetof(pmDispatch_t, MachineIdle) == 2 * sizeof(void *), "MachineIdle offset mismatch");
static_assert(offsetof(pmDispatch_t, exitIdle) == 6 * sizeof(void *), "exitIdle offset mismatch");
static_assert(sizeof(pmCallBacks_t) == 27 * sizeof(void *), "pmCallBacks_t size mismatch");
static_assert(offsetof(pmCallBacks_t, initComplete) == 2 * sizeof(void *), "initComplete offset mismatch");

static const char *kHltBootArgument = "-rmbpmidle-hlt";
static const char *kC1BootArgument = "-rmbpmidle-c1";
static const char *kC2BootArgument = "-rmbpmidle-c2";
static const uint32_t kSymbolRegister = 1U << 0;
static const uint32_t kSymbolDispatch = 1U << 1;
static const uint32_t kSymbolInitDone = 1U << 2;
static const uint32_t kSymbolCpuNumber = 1U << 3;
static const uint32_t kSymbolMachAbsoluteTime = 1U << 4;
static const uint32_t kCpuidMaxLeafMwait = 5U;
static const uint32_t kCpuidMonitorBit = 1U << 3;
static const uint32_t kCpuidMwaitExtensions = 1U << 0;
static const uint32_t kCpuidMwaitInterruptBreak = 1U << 1;
static const uint32_t kCpuidArat = 1U << 2;
static const uint32_t kMwaitInterruptBreak = 1U;
static const uint32_t kMonitorLineBytes = 64U;
static const uint16_t kC2SystemIoPort = 0x414U;
static const uint64_t kC2TargetResidencyNs = 36000ULL;
static const uint64_t kNoDeadline = ~0ULL;

using PMRegisterFunction = void (*)(uint32_t, pmDispatch_t *, pmCallBacks_t *);
using CpuNumberFunction = int (*)(void);
using GetMyLCPUFunction = x86_lcpu_t *(*)(void);
using InterruptPendingFunction = boolean_t (*)(void);
using MachAbsoluteTimeFunction = uint64_t (*)(void);

struct MwaitCapabilities {
	uint32_t mask;
	uint32_t minLineBytes;
	uint32_t maxLineBytes;
	uint32_t c1Substates;
};

struct C2Capabilities {
	uint32_t mask;
	uint32_t leaf6Eax;
};

// MONITOR watches this private, wired kernel-data cache line. Each logical CPU
// owns a separate 64-byte line; counters are kept elsewhere to avoid false wakeups.
struct alignas(64) WakeLine {
	volatile uint64_t sequence;
	uint8_t padding[56];
};
static_assert(sizeof(WakeLine) == 64, "WakeLine must occupy one cache line");

struct alignas(64) PerCpuCounters {
	uint64_t entries;
	uint64_t returns;
	uint64_t hltEntries;
	uint64_t mwaitEntries;
	uint64_t mwaitSkipped;
	uint64_t elapsedTscTicks;
	uint64_t hltElapsedTscTicks;
	uint64_t mwaitElapsedTscTicks;
	uint64_t c2Entries;
	uint64_t c2Returns;
	uint64_t c2ElapsedNs;
	uint64_t c2DurationInvalid;
	uint64_t c2FallbackPendingInterrupt;
	uint64_t c2FallbackDeadlineNear;
	uint64_t c2FallbackTimebase;
	uint64_t c2FallbackContext;
	uint64_t c2FallbackWakeSequence;
	uint64_t c2FallbackArat;
};

static PMRegisterFunction gPMRegister;
static pmDispatch_t **gPMDispatchSlot;
static uint32_t *gPMInitDoneAddress;
static CpuNumberFunction gCpuNumber;
static GetMyLCPUFunction gGetMyLCPU;
static InterruptPendingFunction gInterruptPending;
static MachAbsoluteTimeFunction gMachAbsoluteTime;
static volatile uint32_t gState = MPM_STATE_PENDING;
static volatile uint32_t gMode = MPM_MODE_DISABLED;
static volatile uint32_t gC1Requested;
static volatile uint32_t gC1BootCapabilityMask;
static volatile uint32_t gC1BootMinMonitorLine;
static volatile uint32_t gC1BootMaxMonitorLine;
static volatile uint32_t gC1BootSubstates;
static volatile uint32_t gC2Requested;
static volatile uint32_t gC2BootCapabilityMask;
static volatile uint32_t gC2CallbackMask;
static volatile uint32_t gC2RuntimeEnabled;
static volatile uint32_t gC2BootFallbackReason;
static volatile uint32_t gSymbolsMask;
static volatile uint32_t gLogicalCpuCount;
static volatile uint64_t gInvalidCpuIndex;
static volatile uint64_t gInvalidExitIdleCpu;
static volatile uint32_t gAttempted;
static WakeLine gWakeLines[MPM_MAX_LOGICAL_CPUS];
static volatile uint64_t gLastWakeSequence[MPM_MAX_LOGICAL_CPUS];
static volatile uint32_t gCpuC1Checked[MPM_MAX_LOGICAL_CPUS];
static volatile uint32_t gCpuC1Capabilities[MPM_MAX_LOGICAL_CPUS];
static volatile uint32_t gCpuC2Checked[MPM_MAX_LOGICAL_CPUS];
static volatile uint32_t gCpuC2Capabilities[MPM_MAX_LOGICAL_CPUS];
static PerCpuCounters gCounters[MPM_MAX_LOGICAL_CPUS];

static MwaitCapabilities readMwaitCapabilities(void) {
	MwaitCapabilities caps = {};
	const mt_cpuid root = mt_cpuid_read(0, 0);
	if (root.a < 1U) return caps;
	const mt_cpuid leaf1 = mt_cpuid_read(1, 0);
	if ((leaf1.c & kCpuidMonitorBit) != 0U) caps.mask |= MPM_C1_CAP_MONITOR;
	if (root.a < kCpuidMaxLeafMwait) return caps;

	const mt_cpuid leaf5 = mt_cpuid_read(kCpuidMaxLeafMwait, 0);
	caps.mask |= MPM_C1_CAP_LEAF5;
	caps.minLineBytes = leaf5.a & 0xFFFFU;
	caps.maxLineBytes = leaf5.b & 0xFFFFU;
	caps.c1Substates = (leaf5.d >> 4) & 0xFU;
	if (caps.c1Substates != 0U) caps.mask |= MPM_C1_CAP_SUBSTATE;
	if ((leaf5.c & kCpuidMwaitExtensions) != 0U) caps.mask |= MPM_C1_CAP_EXTENSIONS;
	if ((leaf5.c & kCpuidMwaitInterruptBreak) != 0U) caps.mask |= MPM_C1_CAP_INTERRUPT_BREAK;
	if (caps.minLineBytes != 0U && caps.minLineBytes <= kMonitorLineBytes &&
	    caps.maxLineBytes >= kMonitorLineBytes)
		caps.mask |= MPM_C1_CAP_MONITOR_LINE;
	return caps;
}

static C2Capabilities readC2Capabilities(void) {
	C2Capabilities caps = {};
	const mt_cpuid root = mt_cpuid_read(0, 0);
	if (root.a < 6U) return caps;
	const mt_cpuid leaf6 = mt_cpuid_read(6, 0);
	caps.mask |= MPM_C2_CAP_LEAF6;
	caps.leaf6Eax = leaf6.a;
	if ((leaf6.a & kCpuidArat) != 0U) caps.mask |= MPM_C2_CAP_ARAT;
	return caps;
}

static uint64_t readOrderedTsc(void) {
	uint32_t lo = 0, hi = 0;
	__asm__ volatile("lfence; rdtsc; lfence" : "=a"(lo), "=d"(hi) : : "memory");
	return (static_cast<uint64_t>(hi) << 32) | lo;
}

static inline uint64_t loadWakeSequence(uint32_t cpu) {
	return __atomic_load_n(&gWakeLines[cpu].sequence, __ATOMIC_ACQUIRE);
}

static inline void monitorWakeSequence(uint32_t cpu) {
	const volatile uint64_t *address = &gWakeLines[cpu].sequence;
	__asm__ volatile("monitor" : : "a"(address), "c"(0U), "d"(0U) : "memory");
}

static inline void enterC1Mwait(void) {
	// On AMD, MWAIT ECX[0] supplies the IF value seen by the instruction.
	// Keep architectural IF disabled and request interrupt-break exactly as
	// Linux acpi_idle does; MachineIdle must return to XNU with IF still clear.
	__asm__ volatile("mwait" : : "a"(0U), "c"(kMwaitInterruptBreak) : "memory");
}

static uint64_t nextLocalTimerDeadlineNs(const x86_lcpu_t *lcpu) {
	if (!lcpu) return 0;
	const uint64_t requested = __atomic_load_n(&lcpu->rtcDeadline, __ATOMIC_ACQUIRE);
	const uint64_t programmed = __atomic_load_n(&lcpu->rtcPop, __ATOMIC_ACQUIRE);
	const bool requestedFinite = requested != 0 && requested != kNoDeadline;
	const bool programmedFinite = programmed != 0 && programmed != kNoDeadline;
	if (requestedFinite && programmedFinite) return requested < programmed ? requested : programmed;
	if (requestedFinite) return requested;
	if (programmedFinite) return programmed;
	return 0;
}

static void enterC1OrHlt(uint32_t index, bool *usedMwait, bool *skippedMwait, bool *usedHlt) {
	if (!__atomic_load_n(&gCpuC1Checked[index], __ATOMIC_ACQUIRE)) {
		const MwaitCapabilities localCaps = readMwaitCapabilities();
		__atomic_store_n(&gCpuC1Capabilities[index], localCaps.mask, __ATOMIC_RELAXED);
		__atomic_store_n(&gCpuC1Checked[index], 1U, __ATOMIC_RELEASE);
	}

	const uint32_t caps = __atomic_load_n(&gCpuC1Capabilities[index], __ATOMIC_ACQUIRE);
	if ((caps & MPM_C1_CAP_REQUIRED) == MPM_C1_CAP_REQUIRED) {
		const uint64_t beforeMonitor = loadWakeSequence(index);
		if (beforeMonitor != gLastWakeSequence[index]) {
			gLastWakeSequence[index] = beforeMonitor;
			*skippedMwait = true;
		} else {
			monitorWakeSequence(index);
			const uint64_t afterMonitor = loadWakeSequence(index);
			if (afterMonitor != beforeMonitor) {
				gLastWakeSequence[index] = afterMonitor;
				*skippedMwait = true;
			} else {
				const uint64_t waitStart = readOrderedTsc();
				__atomic_fetch_add(&gCounters[index].mwaitEntries, 1ULL, __ATOMIC_RELAXED);
				enterC1Mwait();
				gLastWakeSequence[index] = loadWakeSequence(index);
				const uint64_t waitElapsed = readOrderedTsc() - waitStart;
				__atomic_fetch_add(&gCounters[index].mwaitElapsedTscTicks,
				    waitElapsed, __ATOMIC_RELAXED);
				*usedMwait = true;
			}
		}
	} else {
		// Per-CPU CPUID disagreement fails closed to XNU's original HLT path.
		__atomic_fetch_add(&gCounters[index].hltEntries, 1ULL, __ATOMIC_RELAXED);
		__asm__ volatile("sti; hlt; cli" ::: "memory");
		*usedHlt = true;
	}

	if (*skippedMwait)
		__atomic_fetch_add(&gCounters[index].mwaitSkipped, 1ULL, __ATOMIC_RELAXED);
}

enum C2FallbackReason {
	kC2FallbackPendingInterrupt,
	kC2FallbackDeadlineNear,
	kC2FallbackTimebase,
	kC2FallbackContext,
	kC2FallbackWakeSequence,
	kC2FallbackArat
};

static void countC2Fallback(uint32_t cpu, C2FallbackReason reason) {
	switch (reason) {
		case kC2FallbackPendingInterrupt:
			__atomic_fetch_add(&gCounters[cpu].c2FallbackPendingInterrupt, 1ULL, __ATOMIC_RELAXED);
			break;
		case kC2FallbackDeadlineNear:
			__atomic_fetch_add(&gCounters[cpu].c2FallbackDeadlineNear, 1ULL, __ATOMIC_RELAXED);
			break;
		case kC2FallbackTimebase:
			__atomic_fetch_add(&gCounters[cpu].c2FallbackTimebase, 1ULL, __ATOMIC_RELAXED);
			break;
		case kC2FallbackContext:
			__atomic_fetch_add(&gCounters[cpu].c2FallbackContext, 1ULL, __ATOMIC_RELAXED);
			break;
		case kC2FallbackWakeSequence:
			__atomic_fetch_add(&gCounters[cpu].c2FallbackWakeSequence, 1ULL, __ATOMIC_RELAXED);
			break;
		case kC2FallbackArat:
			__atomic_fetch_add(&gCounters[cpu].c2FallbackArat, 1ULL, __ATOMIC_RELAXED);
			break;
	}
}

static bool tryEnterC2SystemIo(uint32_t index) {
	if (!__atomic_load_n(&gC2RuntimeEnabled, __ATOMIC_ACQUIRE) ||
	    !gGetMyLCPU || !gInterruptPending || !gMachAbsoluteTime) {
		countC2Fallback(index, kC2FallbackContext);
		return false;
	}
	if (!__atomic_load_n(&gCpuC2Checked[index], __ATOMIC_ACQUIRE)) {
		const C2Capabilities localCaps = readC2Capabilities();
		__atomic_store_n(&gCpuC2Capabilities[index], localCaps.mask, __ATOMIC_RELAXED);
		__atomic_store_n(&gCpuC2Checked[index], 1U, __ATOMIC_RELEASE);
	}
	const uint32_t caps = __atomic_load_n(&gCpuC2Capabilities[index], __ATOMIC_ACQUIRE);
	if ((caps & MPM_C2_CAP_REQUIRED) != MPM_C2_CAP_REQUIRED) {
		countC2Fallback(index, kC2FallbackArat);
		return false;
	}

	x86_lcpu_t *lcpu = gGetMyLCPU();
	if (!lcpu || lcpu->cpu_num != index) {
		countC2Fallback(index, kC2FallbackContext);
		return false;
	}
	const uint64_t sequenceBefore = loadWakeSequence(index);
	if (sequenceBefore != gLastWakeSequence[index]) {
		gLastWakeSequence[index] = sequenceBefore;
		countC2Fallback(index, kC2FallbackWakeSequence);
		return false;
	}

	const uint64_t currentNs = gMachAbsoluteTime();
	if (currentNs == 0) {
		countC2Fallback(index, kC2FallbackTimebase);
		return false;
	}
	const uint64_t deadline = nextLocalTimerDeadlineNs(lcpu);
	if (deadline != 0 && (deadline <= currentNs || deadline - currentNs <= kC2TargetResidencyNs)) {
		countC2Fallback(index, kC2FallbackDeadlineNear);
		return false;
	}
	if (gInterruptPending()) {
		countC2Fallback(index, kC2FallbackPendingInterrupt);
		return false;
	}
	if (loadWakeSequence(index) != sequenceBefore) {
		gLastWakeSequence[index] = loadWakeSequence(index);
		countC2Fallback(index, kC2FallbackWakeSequence);
		return false;
	}

	const bool pendingAtFinalCheck = gInterruptPending();
	const uint64_t sequenceAtFinalCheck = loadWakeSequence(index);
	if (pendingAtFinalCheck || sequenceAtFinalCheck != sequenceBefore) {
		if (sequenceAtFinalCheck != sequenceBefore) gLastWakeSequence[index] = sequenceAtFinalCheck;
		countC2Fallback(index, pendingAtFinalCheck ? kC2FallbackPendingInterrupt : kC2FallbackWakeSequence);
		return false;
	}
	const uint64_t startNs = gMachAbsoluteTime();
	if (startNs == 0) {
		countC2Fallback(index, kC2FallbackTimebase);
		return false;
	}
	if (deadline != 0 && (deadline <= startNs || deadline - startNs <= kC2TargetResidencyNs)) {
		countC2Fallback(index, kC2FallbackDeadlineNear);
		return false;
	}

	// ACPI C2 on this F.22 firmware is a read of the 8-bit SystemIO GAS at
	// 0x414. Linux performs inb() with interrupts disabled; the extra ACPI timer
	// read is an Intel-only legacy workaround and is intentionally not used here.
	uint8_t value = 0;
	__atomic_fetch_add(&gCounters[index].c2Entries, 1ULL, __ATOMIC_RELAXED);
	__asm__ volatile("inb %w1, %0" : "=a"(value) : "Nd"(kC2SystemIoPort) : "memory");
	(void)value;
	const uint64_t endNs = gMachAbsoluteTime();
	if (endNs >= startNs) {
		__atomic_fetch_add(&gCounters[index].c2ElapsedNs, endNs - startNs, __ATOMIC_RELAXED);
	} else {
		__atomic_fetch_add(&gCounters[index].c2DurationInvalid, 1ULL, __ATOMIC_RELAXED);
	}
	gLastWakeSequence[index] = loadWakeSequence(index);
	__atomic_fetch_add(&gCounters[index].c2Returns, 1ULL, __ATOMIC_RELAXED);
	return true;
}

static uint64_t mendocinoMachineIdle(uint64_t maxIdleDuration) {
	(void)maxIdleDuration;
	__asm__ volatile("cli" ::: "memory");
	const int cpu = gCpuNumber ? gCpuNumber() : -1;
	const uint64_t start = readOrderedTsc();
	if (cpu < 0 || static_cast<uint32_t>(cpu) >= MPM_MAX_LOGICAL_CPUS) {
		__atomic_fetch_add(&gInvalidCpuIndex, 1ULL, __ATOMIC_RELAXED);
		__asm__ volatile("sti; hlt; cli" ::: "memory");
		return 0;
	}

	const uint32_t index = static_cast<uint32_t>(cpu);
	__atomic_fetch_add(&gCounters[index].entries, 1ULL, __ATOMIC_RELAXED);
	bool usedMwait = false;
	bool skippedMwait = false;
	bool usedHlt = false;
	const uint32_t mode = __atomic_load_n(&gMode, __ATOMIC_ACQUIRE);

	if (mode == MPM_MODE_C2_SYSTEMIO) {
		if (!tryEnterC2SystemIo(index))
			enterC1OrHlt(index, &usedMwait, &skippedMwait, &usedHlt);
	} else if (mode == MPM_MODE_C1_MWAIT || mode == MPM_MODE_C2_C1_FALLBACK) {
		enterC1OrHlt(index, &usedMwait, &skippedMwait, &usedHlt);
	} else {
		__atomic_fetch_add(&gCounters[index].hltEntries, 1ULL, __ATOMIC_RELAXED);
		__asm__ volatile("sti; hlt; cli" ::: "memory");
		usedHlt = true;
	}

	const uint64_t elapsed = readOrderedTsc() - start;
	__atomic_fetch_add(&gCounters[index].elapsedTscTicks, elapsed, __ATOMIC_RELAXED);
	if (usedHlt)
		__atomic_fetch_add(&gCounters[index].hltElapsedTscTicks, elapsed, __ATOMIC_RELAXED);
	__atomic_fetch_add(&gCounters[index].returns, 1ULL, __ATOMIC_RELAXED);
	return 0;
}

// XNU calls exitIdle before sending the scheduler IPI. Updating the monitored
// per-CPU sequence closes the MONITOR/check/MWAIT lost-wakeup window. Returning
// TRUE preserves XNU's existing IPI delivery and scheduler path.
static boolean_t mendocinoExitIdle(x86_lcpu_t *lcpu) {
	if (!lcpu || lcpu->cpu_num >= MPM_MAX_LOGICAL_CPUS) {
		__atomic_fetch_add(&gInvalidExitIdleCpu, 1ULL, __ATOMIC_RELAXED);
		return TRUE;
	}
	const uint32_t cpu = lcpu->cpu_num;
	__atomic_fetch_add(&gWakeLines[cpu].sequence, 1ULL, __ATOMIC_RELEASE);
	return TRUE;
}

static pmDispatch_t gDispatch = {};

static pmDispatch_t *loadCurrentDispatch(void) {
	return gPMDispatchSlot ? __atomic_load_n(gPMDispatchSlot, __ATOMIC_ACQUIRE) : nullptr;
}

static uint32_t loadInitDone(void) {
	return gPMInitDoneAddress ? __atomic_load_n(gPMInitDoneAddress, __ATOMIC_ACQUIRE) : 0;
}

void mpmResolveAndRegister(KernelPatcher &patcher) {
	// Resolve CPPC helpers only when explicitly requested. No MSR is read or
	// written here; all CPPC access remains a manual user-client operation.
	mpmCppcInitialize(patcher);
	const bool hltRequested = checkKernelArgument(kHltBootArgument);
	const bool c1Requested = checkKernelArgument(kC1BootArgument);
	const bool c2Requested = checkKernelArgument(kC2BootArgument);
	const uint32_t requestedModes = static_cast<uint32_t>(hltRequested) +
	    static_cast<uint32_t>(c1Requested) + static_cast<uint32_t>(c2Requested);
	if (requestedModes == 0) {
		__atomic_store_n(&gState, MPM_STATE_DISABLED, __ATOMIC_RELEASE);
		MPM_TRACE("registration disabled; no idle mode argument is present");
		return;
	}
	if (__atomic_exchange_n(&gAttempted, 1U, __ATOMIC_ACQ_REL)) {
		MPM_TRACE("registration attempt ignored; already attempted");
		return;
	}

	const mach_vm_address_t registerAddress = patcher.solveSymbol(KernelPatcher::KernelID, "_pmKextRegister");
	const mach_vm_address_t dispatchAddress = patcher.solveSymbol(KernelPatcher::KernelID, "_pmDispatch");
	const mach_vm_address_t initDoneAddress = patcher.solveSymbol(KernelPatcher::KernelID, "_pmInitDone");
	const mach_vm_address_t cpuNumberAddress = patcher.solveSymbol(KernelPatcher::KernelID, "_cpu_number");
	const mach_vm_address_t machAbsoluteTimeAddress = c2Requested ?
	    patcher.solveSymbol(KernelPatcher::KernelID, "_mach_absolute_time") : 0;

	uint32_t mask = 0;
	if (registerAddress) mask |= kSymbolRegister;
	if (dispatchAddress) mask |= kSymbolDispatch;
	if (initDoneAddress) mask |= kSymbolInitDone;
	if (cpuNumberAddress) mask |= kSymbolCpuNumber;
	if (machAbsoluteTimeAddress) mask |= kSymbolMachAbsoluteTime;
	__atomic_store_n(&gSymbolsMask, mask, __ATOMIC_RELEASE);
	const uint32_t requiredSymbolMask = kSymbolRegister | kSymbolDispatch | kSymbolInitDone | kSymbolCpuNumber;
	if ((mask & requiredSymbolMask) != requiredSymbolMask ||
	    (dispatchAddress % alignof(void *)) != 0 || (initDoneAddress % alignof(uint32_t)) != 0) {
		__atomic_store_n(&gState, MPM_STATE_SYMBOLS_MISSING, __ATOMIC_RELEASE);
		MPM_TRACE("refused: symbol/alignment check mask=0x%x register=%u dispatch=%u initDone=%u cpuNumber=%u",
		    mask, registerAddress != 0, dispatchAddress != 0, initDoneAddress != 0, cpuNumberAddress != 0);
		return;
	}

	gPMRegister = reinterpret_cast<PMRegisterFunction>(registerAddress);
	gPMDispatchSlot = reinterpret_cast<pmDispatch_t **>(dispatchAddress);
	gPMInitDoneAddress = reinterpret_cast<uint32_t *>(initDoneAddress);
	gCpuNumber = reinterpret_cast<CpuNumberFunction>(cpuNumberAddress);
	gMachAbsoluteTime = reinterpret_cast<MachAbsoluteTimeFunction>(machAbsoluteTimeAddress);

	const mt_cpu_features cpu = mt_detect_cpu();
	if (!cpu.amd || cpu.family != 0x17 || cpu.model != 0xA0 ||
	    cpu.logical_id_capacity != MPM_MAX_LOGICAL_CPUS || !cpu.invariant_tsc) {
		__atomic_store_n(&gState, MPM_STATE_UNSUPPORTED_CPU, __ATOMIC_RELEASE);
		MPM_TRACE("refused: CPUID family=0x%x model=0x%x logical=%u invariantTsc=%u",
		    cpu.family, cpu.model, cpu.logical_id_capacity, cpu.invariant_tsc);
		return;
	}
	__atomic_store_n(&gLogicalCpuCount, cpu.logical_id_capacity, __ATOMIC_RELEASE);
	__atomic_store_n(&gC1Requested, c1Requested ? 1U : 0U, __ATOMIC_RELEASE);
	__atomic_store_n(&gC2Requested, c2Requested ? 1U : 0U, __ATOMIC_RELEASE);

	if (requestedModes > 1U) {
		__atomic_store_n(&gMode, MPM_MODE_HLT_ARGUMENT_CONFLICT, __ATOMIC_RELEASE);
		MPM_TRACE("multiple idle mode arguments present; fail-closed to HLT-only mode");
	} else if (c1Requested) {
		const MwaitCapabilities caps = readMwaitCapabilities();
		__atomic_store_n(&gC1BootCapabilityMask, caps.mask, __ATOMIC_RELEASE);
		__atomic_store_n(&gC1BootMinMonitorLine, caps.minLineBytes, __ATOMIC_RELEASE);
		__atomic_store_n(&gC1BootMaxMonitorLine, caps.maxLineBytes, __ATOMIC_RELEASE);
		__atomic_store_n(&gC1BootSubstates, caps.c1Substates, __ATOMIC_RELEASE);
		if ((caps.mask & MPM_C1_CAP_REQUIRED) == MPM_C1_CAP_REQUIRED) {
			__atomic_store_n(&gMode, MPM_MODE_C1_MWAIT, __ATOMIC_RELEASE);
			const int cpuIndex = gCpuNumber();
			if (cpuIndex >= 0 && static_cast<uint32_t>(cpuIndex) < MPM_MAX_LOGICAL_CPUS) {
				__atomic_store_n(&gCpuC1Capabilities[cpuIndex], caps.mask, __ATOMIC_RELAXED);
				__atomic_store_n(&gCpuC1Checked[cpuIndex], 1U, __ATOMIC_RELEASE);
			}
		} else {
			__atomic_store_n(&gMode, MPM_MODE_HLT_C1_UNSUPPORTED, __ATOMIC_RELEASE);
		}
	} else if (c2Requested) {
		const MwaitCapabilities c1Caps = readMwaitCapabilities();
		__atomic_store_n(&gC1BootCapabilityMask, c1Caps.mask, __ATOMIC_RELEASE);
		__atomic_store_n(&gC1BootMinMonitorLine, c1Caps.minLineBytes, __ATOMIC_RELEASE);
		__atomic_store_n(&gC1BootMaxMonitorLine, c1Caps.maxLineBytes, __ATOMIC_RELEASE);
		__atomic_store_n(&gC1BootSubstates, c1Caps.c1Substates, __ATOMIC_RELEASE);
		const C2Capabilities c2Caps = readC2Capabilities();
		__atomic_store_n(&gC2BootCapabilityMask, c2Caps.mask, __ATOMIC_RELEASE);
		if ((c1Caps.mask & MPM_C1_CAP_REQUIRED) == MPM_C1_CAP_REQUIRED) {
			const int cpuIndex = gCpuNumber();
			if (cpuIndex >= 0 && static_cast<uint32_t>(cpuIndex) < MPM_MAX_LOGICAL_CPUS) {
				__atomic_store_n(&gCpuC1Capabilities[cpuIndex], c1Caps.mask, __ATOMIC_RELAXED);
				__atomic_store_n(&gCpuC1Checked[cpuIndex], 1U, __ATOMIC_RELEASE);
			}
		}
		if ((c2Caps.mask & MPM_C2_CAP_REQUIRED) != MPM_C2_CAP_REQUIRED) {
			__atomic_store_n(&gMode, MPM_MODE_C2_C1_FALLBACK, __ATOMIC_RELEASE);
			__atomic_store_n(&gC2BootFallbackReason, MPM_C2_BOOT_NO_ARAT, __ATOMIC_RELEASE);
		} else if (!gMachAbsoluteTime) {
			__atomic_store_n(&gMode, MPM_MODE_C2_C1_FALLBACK, __ATOMIC_RELEASE);
			__atomic_store_n(&gC2BootFallbackReason, MPM_C2_BOOT_TIMEBASE_SYMBOL_MISSING, __ATOMIC_RELEASE);
		} else {
			__atomic_store_n(&gMode, MPM_MODE_C2_SYSTEMIO, __ATOMIC_RELEASE);
		}
	} else {
		__atomic_store_n(&gMode, MPM_MODE_HLT, __ATOMIC_RELEASE);
	}

	pmDispatch_t *existing = loadCurrentDispatch();
	const uint32_t initBefore = loadInitDone();
	if (existing) {
		__atomic_store_n(&gState, MPM_STATE_EXISTING_OWNER, __ATOMIC_RELEASE);
		MPM_TRACE("refused: existing pmDispatch owner present; pmInitDone=%u", initBefore);
		return;
	}
	if (initBefore != 0) {
		__atomic_store_n(&gState, MPM_STATE_LATE_INIT, __ATOMIC_RELEASE);
		MPM_TRACE("refused: pmInitDone=%u with no owner; registration is limited to pre-init", initBefore);
		return;
	}

	gDispatch.MachineIdle = &mendocinoMachineIdle;
	pmCallBacks_t callbacks = {};
	if (c1Requested || c2Requested)
		gDispatch.exitIdle = &mendocinoExitIdle;
	if (loadCurrentDispatch() != nullptr) {
		__atomic_store_n(&gState, MPM_STATE_EXISTING_OWNER, __ATOMIC_RELEASE);
		MPM_TRACE("refused: owner appeared immediately before registration");
		return;
	}
	MPM_TRACE("registering idle provider ABI=%u mode=%u C1-caps=0x%x C2-caps=0x%x; HLT fallback retained",
	    PM_DISPATCH_VERSION, __atomic_load_n(&gMode, __ATOMIC_ACQUIRE),
	    __atomic_load_n(&gC1BootCapabilityMask, __ATOMIC_ACQUIRE),
	    __atomic_load_n(&gC2BootCapabilityMask, __ATOMIC_ACQUIRE));
	gPMRegister(PM_DISPATCH_VERSION, &gDispatch, &callbacks);

	if (loadCurrentDispatch() != &gDispatch) {
		__atomic_store_n(&gState, MPM_STATE_REGISTRATION_MISMATCH, __ATOMIC_RELEASE);
		MPM_TRACE("registration returned with unexpected owner state; no unregister attempted");
		return;
	}

	if (c2Requested) {
		gGetMyLCPU = callbacks.GetMyLCPU;
		gInterruptPending = callbacks.InterruptPending;
		uint32_t callbackMask = 0;
		if (gGetMyLCPU) callbackMask |= MPM_C2_CALLBACK_LCPU;
		if (gInterruptPending) callbackMask |= MPM_C2_CALLBACK_INTERRUPT;
		__atomic_store_n(&gC2CallbackMask, callbackMask, __ATOMIC_RELEASE);
		if (__atomic_load_n(&gMode, __ATOMIC_ACQUIRE) == MPM_MODE_C2_SYSTEMIO) {
			if ((callbackMask & MPM_C2_CALLBACK_REQUIRED) == MPM_C2_CALLBACK_REQUIRED && gMachAbsoluteTime) {
				__atomic_store_n(&gC2RuntimeEnabled, 1U, __ATOMIC_RELEASE);
			} else {
				__atomic_store_n(&gMode, MPM_MODE_C2_C1_FALLBACK, __ATOMIC_RELEASE);
				__atomic_store_n(&gC2BootFallbackReason,
				    gMachAbsoluteTime ? MPM_C2_BOOT_CALLBACKS_MISSING : MPM_C2_BOOT_TIMEBASE_SYMBOL_MISSING,
				    __ATOMIC_RELEASE);
			}
		}
	}
	if (!callbacks.initComplete) {
		__atomic_store_n(&gState, MPM_STATE_CALLBACK_MISSING, __ATOMIC_RELEASE);
		MPM_TRACE("registered but initComplete callback absent; provider remains resident");
		return;
	}

	callbacks.initComplete();
	const uint32_t initAfter = loadInitDone();
	if (loadCurrentDispatch() == &gDispatch && initAfter == 1) {
		__atomic_store_n(&gState, MPM_STATE_REGISTERED, __ATOMIC_RELEASE);
		MPM_TRACE("registered mode=%u; pmInitDone %u->%u; C3 remains disabled C2-runtime=%u",
		    __atomic_load_n(&gMode, __ATOMIC_ACQUIRE), initBefore, initAfter,
		    __atomic_load_n(&gC2RuntimeEnabled, __ATOMIC_ACQUIRE));
	} else {
		__atomic_store_n(&gState, MPM_STATE_REGISTRATION_MISMATCH, __ATOMIC_RELEASE);
		MPM_TRACE("registration postcondition failed; owner-self=%u pmInitDone=%u; no unregister attempted",
		    loadCurrentDispatch() == &gDispatch, initAfter);
	}
}

void mpmCopySnapshot(struct mpm_idle_snapshot *snapshot) {
	if (!snapshot) return;
	bzero(snapshot, sizeof(*snapshot));
	snapshot->magic = MPM_IDLE_MAGIC;
	snapshot->version = MPM_IDLE_VERSION;
	snapshot->size = sizeof(*snapshot);
	snapshot->state = __atomic_load_n(&gState, __ATOMIC_ACQUIRE);
	snapshot->mode = __atomic_load_n(&gMode, __ATOMIC_ACQUIRE);
	snapshot->c1_requested = __atomic_load_n(&gC1Requested, __ATOMIC_ACQUIRE);
	snapshot->c1_boot_capability_mask = __atomic_load_n(&gC1BootCapabilityMask, __ATOMIC_ACQUIRE);
	snapshot->c1_boot_min_monitor_line = __atomic_load_n(&gC1BootMinMonitorLine, __ATOMIC_ACQUIRE);
	snapshot->c1_boot_max_monitor_line = __atomic_load_n(&gC1BootMaxMonitorLine, __ATOMIC_ACQUIRE);
	snapshot->c1_boot_substates = __atomic_load_n(&gC1BootSubstates, __ATOMIC_ACQUIRE);
	snapshot->c2_requested = __atomic_load_n(&gC2Requested, __ATOMIC_ACQUIRE);
	snapshot->c2_boot_capability_mask = __atomic_load_n(&gC2BootCapabilityMask, __ATOMIC_ACQUIRE);
	snapshot->c2_callback_mask = __atomic_load_n(&gC2CallbackMask, __ATOMIC_ACQUIRE);
	snapshot->c2_runtime_enabled = __atomic_load_n(&gC2RuntimeEnabled, __ATOMIC_ACQUIRE);
	snapshot->c2_boot_fallback_reason = __atomic_load_n(&gC2BootFallbackReason, __ATOMIC_ACQUIRE);
	snapshot->symbols_mask = __atomic_load_n(&gSymbolsMask, __ATOMIC_ACQUIRE);
	snapshot->logical_cpu_count = __atomic_load_n(&gLogicalCpuCount, __ATOMIC_ACQUIRE);
	snapshot->invalid_cpu_index = __atomic_load_n(&gInvalidCpuIndex, __ATOMIC_RELAXED);
	snapshot->invalid_exit_idle_cpu = __atomic_load_n(&gInvalidExitIdleCpu, __ATOMIC_RELAXED);
	snapshot->abi_version = PM_DISPATCH_VERSION;
	pmDispatch_t *current = loadCurrentDispatch();
	snapshot->pm_dispatch_present = current != nullptr;
	snapshot->pm_init_done = loadInitDone();
	snapshot->owns_dispatch = current == &gDispatch;
	for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
		snapshot->cpu[i].logical_cpu = i;
		snapshot->cpu[i].c1_capability_mask = __atomic_load_n(&gCpuC1Capabilities[i], __ATOMIC_RELAXED);
		snapshot->cpu[i].c1_capability_checked = __atomic_load_n(&gCpuC1Checked[i], __ATOMIC_ACQUIRE);
		snapshot->cpu[i].entries = __atomic_load_n(&gCounters[i].entries, __ATOMIC_RELAXED);
		snapshot->cpu[i].returns = __atomic_load_n(&gCounters[i].returns, __ATOMIC_RELAXED);
		snapshot->cpu[i].hlt_entries = __atomic_load_n(&gCounters[i].hltEntries, __ATOMIC_RELAXED);
		snapshot->cpu[i].mwait_entries = __atomic_load_n(&gCounters[i].mwaitEntries, __ATOMIC_RELAXED);
		snapshot->cpu[i].mwait_skipped = __atomic_load_n(&gCounters[i].mwaitSkipped, __ATOMIC_RELAXED);
		snapshot->cpu[i].elapsed_tsc_ticks = __atomic_load_n(&gCounters[i].elapsedTscTicks, __ATOMIC_RELAXED);
		snapshot->cpu[i].hlt_elapsed_tsc_ticks = __atomic_load_n(&gCounters[i].hltElapsedTscTicks, __ATOMIC_RELAXED);
		snapshot->cpu[i].mwait_elapsed_tsc_ticks = __atomic_load_n(&gCounters[i].mwaitElapsedTscTicks, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_capability_mask = __atomic_load_n(&gCpuC2Capabilities[i], __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_capability_checked = __atomic_load_n(&gCpuC2Checked[i], __ATOMIC_ACQUIRE);
		snapshot->cpu[i].c2_entries = __atomic_load_n(&gCounters[i].c2Entries, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_returns = __atomic_load_n(&gCounters[i].c2Returns, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_elapsed_ns = __atomic_load_n(&gCounters[i].c2ElapsedNs, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_duration_invalid = __atomic_load_n(&gCounters[i].c2DurationInvalid, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_fallback_pending_interrupt = __atomic_load_n(&gCounters[i].c2FallbackPendingInterrupt, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_fallback_deadline_near = __atomic_load_n(&gCounters[i].c2FallbackDeadlineNear, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_fallback_timebase = __atomic_load_n(&gCounters[i].c2FallbackTimebase, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_fallback_context = __atomic_load_n(&gCounters[i].c2FallbackContext, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_fallback_wake_sequence = __atomic_load_n(&gCounters[i].c2FallbackWakeSequence, __ATOMIC_RELAXED);
		snapshot->cpu[i].c2_fallback_arat = __atomic_load_n(&gCounters[i].c2FallbackArat, __ATOMIC_RELAXED);
	}
}

OSDefineMetaClassAndStructors(MendocinoPowerManagement, IOService);

bool MendocinoPowerManagement::start(IOService *provider) {
	if (!IOService::start(provider)) return false;
	setProperty("MendocinoPowerManagementVersion", "0.4.2");
	setProperty("MendocinoPowerManagementMode", "HLT default; ACPI C1 MWAIT or C2 SystemIO opt-in");
	registerService();
	MPM_TRACE("IOKit service registered; mode and per-CPU counters available through privileged one-shot client");
	return true;
}

IOReturn MendocinoPowerManagement::newUserClient(task_t owningTask, void *securityID,
	    UInt32 type, OSDictionary *properties,
	    LIBKERN_RETURNS_RETAINED IOUserClient **handler) {
	if (!handler || type != 0) return kIOReturnBadArgument;
	*handler = nullptr;
	if (IOUserClient::clientHasPrivilege(securityID, kIOClientPrivilegeAdministrator) != kIOReturnSuccess)
		return kIOReturnNotPermitted;
	MendocinoPowerManagementUserClient *client = new MendocinoPowerManagementUserClient;
	if (!client) return kIOReturnNoMemory;
	if (!client->initWithTask(owningTask, securityID, type, properties) || !client->attach(this)) {
		client->release();
		return kIOReturnError;
	}
	if (!client->start(this)) {
		client->detach(this);
		client->release();
		return kIOReturnError;
	}
	*handler = client;
	return kIOReturnSuccess;
}

void MendocinoPowerManagement::copyIdleSnapshot(struct mpm_idle_snapshot *snapshot) {
	mpmCopySnapshot(snapshot);
}

