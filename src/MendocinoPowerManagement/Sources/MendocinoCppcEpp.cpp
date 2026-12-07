#include "MendocinoPowerManagement.hpp"
#include "../Shared/IdleProtocol.h"
#include "../../MendocinoTelemetry/Shared/MendocinoCpu.h"

#include <Headers/kern_api.hpp>
#include <Headers/kern_patcher.hpp>
#include <sys/systm.h>

// ABI from XNU 11417.140.69 i386/mp.h and i386/mp_events.h.
// SYNC callbacks execute serially on active CPUs with interrupts disabled.
using MpmCpuMask = volatile uint64_t;
using MpmCpu = uint32_t;
using MpmSync = int;
using MpmCpuAction = void (*)(void *);
using MpmCpuCall = MpmCpu (*)(MpmCpuMask, MpmSync, MpmCpuAction, void *);
extern "C" MpmCpu mp_cpus_call(MpmCpuMask, MpmSync, MpmCpuAction, void *);

using MpmCpuNumber = int (*)(void);
using MpmSafeReadMSR = int (*)(uint32_t, uint32_t *, uint32_t *);
using MpmSafeWriteMSR = int (*)(uint32_t, uint64_t);

static constexpr const char *kCppcBootArgument = "-rmbcppc-epp";
static constexpr uint32_t kCppcLeaf = 0x80000008U;
static constexpr uint32_t kCppcFeatureBit = 1U << 27;
static constexpr uint32_t kCpuidMaxExtended = 0x80000000U;
static constexpr uint32_t kCpuidLeafId = 1U;
static constexpr uint64_t kCppcEnableBit = 1ULL;
static constexpr uint32_t kMpmSync = 0; // XNU mp_sync_t::SYNC

enum CppcSymbols : uint32_t {
	kCppcCpuNumber = 1U << 0,
	kCppcSafeRead = 1U << 1,
	kCppcSafeWrite = 1U << 2,
	kCppcCpuCall = 1U << 3
};

struct CppcSavedCpu {
	uint32_t apicId;
	uint32_t originalEpp;
	uint32_t lastEpp;
	uint32_t originalValid;
	uint32_t appliedValid;
	uint32_t blocked;
};
static volatile uint32_t gInitializationBlocked = 0;
static volatile uint32_t gInitializationFailed = 0;
static uint64_t gPreInitRequest[MPM_MAX_LOGICAL_CPUS] {};
static uint64_t gPreparedRequest[MPM_MAX_LOGICAL_CPUS] {};
static CppcSavedCpu gSaved[MPM_MAX_LOGICAL_CPUS] {};
static MpmCpuNumber gCpuNumber = nullptr;
static MpmSafeReadMSR gSafeRead = nullptr;
static MpmSafeWriteMSR gSafeWrite = nullptr;
static MpmCpuCall gCpuCall = nullptr;
static volatile uint32_t gCppcOptIn = 0;
static volatile uint32_t gCppcSymbols = 0;
static volatile uint32_t gCppcBusy = 0;

struct CppcAction {
	struct mpm_cppc_snapshot *snapshot;
	uint32_t desiredEpp;
	uint32_t action;
};

static bool readMsr64(uint32_t msr, uint64_t *value) {
	if (!gSafeRead || !value) return false;
	uint32_t low = 0, high = 0;
	if (gSafeRead(msr, &low, &high) != 0) return false;
	*value = (static_cast<uint64_t>(high) << 32) | low;
	return true;
}

static bool writeMsr64(uint32_t msr, uint64_t value) {
	return gSafeWrite && gSafeWrite(msr, value) == 0;
}

static uint32_t currentApicId(void) {
	return mt_cpuid_read(kCpuidLeafId, 0).b >> 24;
}

static uint32_t currentCpuIndex(void) {
	if (!gCpuNumber) return MPM_MAX_LOGICAL_CPUS;
	const int cpu = gCpuNumber();
	return cpu < 0 ? MPM_MAX_LOGICAL_CPUS : static_cast<uint32_t>(cpu);
}

static uint32_t readOneCpu(struct mpm_cppc_cpu *out) {
	if (!out) return MPM_CPPC_CPU_UNSUPPORTED;
	const uint32_t cpu = currentCpuIndex();
	if (cpu >= MPM_MAX_LOGICAL_CPUS) return MPM_CPPC_CPU_UNSUPPORTED;

	out->logical_cpu = cpu;
	out->apic_id = currentApicId();
	out->seen = 1;
	const mt_cpuid root = mt_cpuid_read(kCpuidMaxExtended, 0);
	const mt_cpuid identity = mt_cpuid_read(1, 0);
	const uint32_t baseFamily = (identity.a >> 8) & 0xFU;
	const uint32_t family = baseFamily + (baseFamily == 0xFU ? ((identity.a >> 20) & 0xFFU) : 0U);
	const uint32_t model = ((identity.a >> 4) & 0xFU) |
	    ((baseFamily == 0xFU || baseFamily == 6U) ? ((identity.a >> 12) & 0xF0U) : 0U);
	if (root.a < kCppcLeaf || family != 0x17U || model != 0xA0U) {
		out->result = MPM_CPPC_CPU_UNSUPPORTED;
		return out->result;
	}

	const mt_cpuid feature = mt_cpuid_read(kCppcLeaf, 0);
	out->cpuid_cppc = (feature.b & kCppcFeatureBit) != 0;
	if (!out->cpuid_cppc) {
		out->result = MPM_CPPC_CPU_UNSUPPORTED;
		return out->result;
	}

	if (!readMsr64(MPM_CPPC_MSR_CAP1, &out->cap1)) {
		out->result = MPM_CPPC_CPU_READ_CAP1_FAILED;
		return out->result;
	}
	if (!readMsr64(MPM_CPPC_MSR_ENABLE, &out->enable)) {
		out->result = MPM_CPPC_CPU_READ_ENABLE_FAILED;
		return out->result;
	}
	if (!readMsr64(MPM_CPPC_MSR_REQUEST, &out->request)) {
		out->result = MPM_CPPC_CPU_READ_REQUEST_FAILED;
		return out->result;
	}
	if (readMsr64(MPM_CPPC_MSR_STATUS, &out->status))
		out->status_msr_valid = 1;
	out->result = (out->enable & kCppcEnableBit) ? MPM_CPPC_CPU_OK : MPM_CPPC_CPU_DISABLED;
	return out->result;
}

static bool changeEpp(uint32_t cpu, struct mpm_cppc_cpu *row, uint32_t wanted,
    uint32_t *failure) {
	if (!row || !failure || cpu >= MPM_MAX_LOGICAL_CPUS) return false;
	uint64_t enable = 0;
	if (!readMsr64(MPM_CPPC_MSR_ENABLE, &enable)) {
		*failure = MPM_CPPC_CPU_READ_ENABLE_FAILED;
		return false;
	}
	if (!(enable & kCppcEnableBit)) {
		*failure = MPM_CPPC_CPU_DISABLED;
		return false;
	}
	uint64_t before = 0;
	if (!readMsr64(MPM_CPPC_MSR_REQUEST, &before)) {
		*failure = MPM_CPPC_CPU_READ_REQUEST_FAILED;
		return false;
	}
	if (!gSaved[cpu].originalValid || gSaved[cpu].apicId != row->apic_id) {
		*failure = MPM_CPPC_CPU_IDENTITY_CHANGED;
		return false;
	}
	// EPP-only management expects the validated autonomous 16..166 policy.
    // An external bound/desired change is rejected, never silently repaired.
    if ((before & 0xFFFFFFULL) != 0x0010A6ULL) {
        *failure = MPM_CPPC_CPU_EXTERNAL_CHANGE;
        return false;
    }
	const uint32_t oldEpp = static_cast<uint32_t>((before & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT);
	const uint32_t expectedEpp = gSaved[cpu].appliedValid ? gSaved[cpu].lastEpp : gSaved[cpu].originalEpp;
	if (oldEpp != expectedEpp) {
		*failure = MPM_CPPC_CPU_EXTERNAL_CHANGE;
		return false;
	}
	const uint64_t request = (before & ~MPM_CPPC_EPP_MASK) |
	    (static_cast<uint64_t>(wanted) << MPM_CPPC_EPP_SHIFT);
	if (oldEpp != wanted && !writeMsr64(MPM_CPPC_MSR_REQUEST, request)) {
		*failure = MPM_CPPC_CPU_WRITE_FAILED;
		return false;
	}
	uint64_t after = 0;
	const bool verified = readMsr64(MPM_CPPC_MSR_REQUEST, &after) &&
	    ((after & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT) == wanted &&
	    (after & ~MPM_CPPC_EPP_MASK) == (before & ~MPM_CPPC_EPP_MASK);
	if (!verified) {
		uint64_t observed = 0;
		if (readMsr64(MPM_CPPC_MSR_REQUEST, &observed) &&
		    ((observed & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT) == wanted) {
			const uint64_t rollback = (observed & ~MPM_CPPC_EPP_MASK) |
			    (static_cast<uint64_t>(oldEpp) << MPM_CPPC_EPP_SHIFT);
			uint64_t restored = 0;
			if (writeMsr64(MPM_CPPC_MSR_REQUEST, rollback) &&
			    readMsr64(MPM_CPPC_MSR_REQUEST, &restored) &&
			    ((restored & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT) == oldEpp &&
			    (restored & ~MPM_CPPC_EPP_MASK) == (observed & ~MPM_CPPC_EPP_MASK)) {
				*failure = MPM_CPPC_CPU_VERIFY_FAILED;
				return false;
			}
			gSaved[cpu].blocked = 1;
			*failure = MPM_CPPC_CPU_ROLLBACK_FAILED;
			return false;
		}
		if (!readMsr64(MPM_CPPC_MSR_REQUEST, &observed))
			gSaved[cpu].blocked = 1;
		*failure = gSaved[cpu].blocked ? MPM_CPPC_CPU_ROLLBACK_FAILED :
		    MPM_CPPC_CPU_EXTERNAL_CHANGE;
		return false;
	}
	return true;
}

static void cppcCpuAction(void *opaque) {
	CppcAction *action = static_cast<CppcAction *>(opaque);
	if (!action || !action->snapshot) return;
	const uint32_t index = currentCpuIndex();
	if (index >= MPM_MAX_LOGICAL_CPUS) return;
	struct mpm_cppc_cpu *row = &action->snapshot->cpu[index];

	if (action->action == MPM_CPPC_READ) {
		readOneCpu(row);
		if (row->seen) action->snapshot->seen_mask |= 1U << index;
		return;
	}

	const uint32_t apic = currentApicId();
	// A sleep/wake transition or firmware may have restored the original
	// request while this kext instance remained loaded. Explicit restore may
	// acknowledge that state without writing; other unexpected EPP changes
	// remain fail-closed.
	if (action->action == MPM_CPPC_RESTORE_EPP && gSaved[index].originalValid &&
	    gSaved[index].apicId == apic) {
		uint64_t currentRequest = 0;
		if (!readMsr64(MPM_CPPC_MSR_REQUEST, &currentRequest)) {
			row->result = MPM_CPPC_CPU_READ_REQUEST_FAILED;
			return;
		}
		const uint32_t currentEpp = static_cast<uint32_t>(
		    (currentRequest & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT);
		if (currentEpp == gSaved[index].originalEpp) {
			gSaved[index].appliedValid = 0;
			gSaved[index].lastEpp = 0;
			gSaved[index].blocked = 0;
			row->last_epp_valid = 0;
			row->result = MPM_CPPC_CPU_OK;
			row->request = currentRequest;
			row->original_epp = gSaved[index].originalEpp;
			row->original_epp_valid = 1;
			return;
		}
	}
	if (!gSaved[index].originalValid) {
		uint64_t request = 0;
		if (!readMsr64(MPM_CPPC_MSR_REQUEST, &request)) {
			row->result = MPM_CPPC_CPU_READ_REQUEST_FAILED;
			return;
		}
		gSaved[index].apicId = apic;
		gSaved[index].originalEpp = static_cast<uint32_t>((request & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT);
		gSaved[index].originalValid = 1;
	}
	if (gSaved[index].apicId != apic) {
		row->result = MPM_CPPC_CPU_IDENTITY_CHANGED;
		return;
	}

	uint32_t target = action->desiredEpp;
	if (action->action == MPM_CPPC_RESTORE_EPP || action->action == MPM_CPPC_ROLLBACK) {
		if (!gSaved[index].appliedValid && action->action == MPM_CPPC_ROLLBACK) {
			row->rollback_result = gSaved[index].blocked ?
			    MPM_CPPC_CPU_ROLLBACK_FAILED : MPM_CPPC_CPU_OK;
			return;
		}
		if (!gSaved[index].appliedValid) {
			row->result = MPM_CPPC_CPU_NO_ORIGINAL;
			return;
		}
		target = gSaved[index].originalEpp;
	}

	uint32_t failure = MPM_CPPC_CPU_OK;
	if (!changeEpp(index, row, target, &failure)) {
		row->result = failure;
		return;
	}
	if (action->action == MPM_CPPC_RESTORE_EPP || action->action == MPM_CPPC_ROLLBACK) {
		gSaved[index].appliedValid = 0;
		if (action->action == MPM_CPPC_ROLLBACK)
			row->rollback_result = MPM_CPPC_CPU_OK;
		else {
			row->last_epp_valid = 0;
			row->result = MPM_CPPC_CPU_OK;
		}
	} else {
		gSaved[index].lastEpp = target;
		gSaved[index].appliedValid = 1;
		row->last_epp = target;
		row->last_epp_valid = 1;
	}
	row->original_epp = gSaved[index].originalEpp;
	row->original_epp_valid = gSaved[index].originalValid;
	row->result = MPM_CPPC_CPU_OK;
	readMsr64(MPM_CPPC_MSR_REQUEST, &row->request);
}

// All initialization work runs only in an explicit user-client transaction.
// REQ has a per-thread view. ENABLE is written once for the verified package.
enum InitAction : uint32_t { InitPrepare = 10, InitUndoPrepare = 11, InitEnable = 12 };
static void initializeCpu(void *opaque) {
    CppcAction *a = static_cast<CppcAction *>(opaque);
    const uint32_t i = currentCpuIndex();
    if (!a || i >= MPM_MAX_LOGICAL_CPUS) return;
    auto &row = a->snapshot->cpu[i];
    row.result = MPM_CPPC_CPU_OK;
    uint64_t value = 0;
    if (currentApicId() != row.apic_id) {
        row.result = MPM_CPPC_CPU_IDENTITY_CHANGED; return;
    }
    if (a->action == InitEnable) {
        if (i != 0) return;
        // No caller ever attempts to clear this write-once bit.
        if (!readMsr64(MPM_CPPC_MSR_ENABLE, &value) || value != 0 ||
            !writeMsr64(MPM_CPPC_MSR_ENABLE, 1))
            row.result = MPM_CPPC_CPU_WRITE_FAILED;
        return;
    }
    if (!readMsr64(MPM_CPPC_MSR_ENABLE, &value) || value != 0) {
        row.result = MPM_CPPC_CPU_EXTERNAL_CHANGE; return;
    }
    if (!readMsr64(MPM_CPPC_MSR_REQUEST, &value)) {
        row.result = MPM_CPPC_CPU_READ_REQUEST_FAILED; return;
    }
    const uint64_t expected = a->action == InitPrepare ? gPreInitRequest[i] : gPreparedRequest[i];
    const uint64_t target = a->action == InitPrepare ? gPreparedRequest[i] : gPreInitRequest[i];
    if (value != expected) {
        row.result = MPM_CPPC_CPU_EXTERNAL_CHANGE; return;
    }
    if (!writeMsr64(MPM_CPPC_MSR_REQUEST, target) ||
        !readMsr64(MPM_CPPC_MSR_REQUEST, &value) || value != target)
        row.result = MPM_CPPC_CPU_VERIFY_FAILED;
}

static bool initializeCppc(struct mpm_cppc_snapshot *s) {
    if (gInitializationBlocked) { s->result = MPM_CPPC_RESULT_PARTIAL_ROLLBACK; return false; }
    // This specific platform has APIC IDs 0..7 and a single package. Reject
    // other layouts instead of assuming that CPU 0 can enable every package.
    const mt_cpuid ext = mt_cpuid_read(0x80000000U, 0);
    const mt_cpuid topology = mt_cpuid_read(0x8000001EU, 0);
    if (ext.a < 0x8000001EU || ((topology.c >> 8) & 7U) != 0 ||
        ((topology.b >> 8) & 0xFFU) != 1U) {
        s->result = MPM_CPPC_RESULT_UNSUPPORTED; return false;
    }
    for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; ++i) {
        auto &r = s->cpu[i];
        const uint32_t low = r.cap1 & 255U, nonlin = (r.cap1 >> 8) & 255U;
        const uint32_t nominal = (r.cap1 >> 16) & 255U, high = (r.cap1 >> 24) & 255U;
        if (r.apic_id != i || r.enable != 0 || gSaved[i].originalValid ||
            !low || low > nonlin || nonlin > nominal || nominal > high || !high) {
            s->result = MPM_CPPC_RESULT_UNSUPPORTED; return false;
        }
        gPreInitRequest[i] = r.request;
        // Maximum=highest, minimum=lowest, desired=0 (autonomous), EPP=balanced.
        // Preserve reserved upper bits; disabled CPPC consumes no request.
        gPreparedRequest[i] = (r.request & ~0xFFFFFFFFULL) | high |
            (static_cast<uint64_t>(low) << 8) | (0x80ULL << 24);
    }
    CppcAction a {s, 0, InitPrepare};
    uint32_t n = gCpuCall(~0ULL, kMpmSync, initializeCpu, &a);
    bool ok = n == MPM_MAX_LOGICAL_CPUS;
    for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; ++i)
        if (s->cpu[i].result != MPM_CPPC_CPU_OK) ok = false;
    if (!ok) {
        // Undo only while ENABLE is still zero and our exact prepared request
        // is present. A fault/foreign write fails closed; never clear ENABLE.
        a.action = InitUndoPrepare;
        gCpuCall(~0ULL, kMpmSync, initializeCpu, &a);
        gInitializationBlocked = 1;
        gInitializationFailed = 1;
        s->result = MPM_CPPC_RESULT_PARTIAL_ROLLBACK;
        return false;
    }
    // Once this call starts, failure is irreversible/uncertain for this boot.
    // Keep all coherent requests in place even if ENABLE readback fails.
    gInitializationBlocked = 1;
    gInitializationFailed = 1;
    a.action = InitEnable;
    n = gCpuCall(~0ULL, kMpmSync, initializeCpu, &a);
    ok = n == MPM_MAX_LOGICAL_CPUS && s->cpu[0].result == MPM_CPPC_CPU_OK;
    a.action = MPM_CPPC_READ;
    gCpuCall(~0ULL, kMpmSync, cppcCpuAction, &a);
    for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; ++i)
        if (s->cpu[i].result != MPM_CPPC_CPU_OK || s->cpu[i].enable != 1 ||
            s->cpu[i].request != gPreparedRequest[i]) ok = false;
    if (ok) gInitializationFailed = 0;
    s->result = ok ? MPM_CPPC_RESULT_OK : MPM_CPPC_RESULT_PARTIAL_ROLLBACK;
    return ok;
}

static bool completeCoverage(const struct mpm_cppc_snapshot *snapshot) {
	if (!snapshot || snapshot->online_cpus != MPM_MAX_LOGICAL_CPUS ||
	    snapshot->expected_cpus != MPM_MAX_LOGICAL_CPUS ||
	    snapshot->seen_mask != ((1U << MPM_MAX_LOGICAL_CPUS) - 1U))
		return false;
	for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
		const struct mpm_cppc_cpu *row = &snapshot->cpu[i];
		if (!row->seen || row->logical_cpu != i || !row->cpuid_cppc ||
		    (row->result != MPM_CPPC_CPU_OK && row->result != MPM_CPPC_CPU_DISABLED))
			return false;
		for (uint32_t j = 0; j < i; j++)
			if (snapshot->cpu[j].apic_id == row->apic_id) return false;
	}
	return true;
}

static bool everyCppcCpuEnabled(const struct mpm_cppc_snapshot *snapshot) {
	for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++)
		if (!(snapshot->cpu[i].enable & kCppcEnableBit) ||
		    snapshot->cpu[i].result != MPM_CPPC_CPU_OK)
			return false;
	return true;
}

static uint32_t profileEpp(uint32_t profile, uint32_t customEpp) {
	switch (profile) {
		case MPM_CPPC_PROFILE_PERFORMANCE: return 0x00U;
		case MPM_CPPC_PROFILE_BALANCED: return 0x80U;
		case MPM_CPPC_PROFILE_EFFICIENCY: return 0xFFU;
		case MPM_CPPC_PROFILE_BALANCED_EFFICIENCY: return 0xC0U;
		case MPM_CPPC_PROFILE_CUSTOM: return customEpp <= 255U ? customEpp : 0xFFFFFFFFU;
		default: return 0xFFFFFFFFU;
	}
}

static uint32_t callAll(struct mpm_cppc_snapshot *snapshot, uint32_t operation, uint32_t epp) {
	CppcAction action { snapshot, epp, operation };
	const MpmCpu count = gCpuCall(0xFFFFFFFFFFFFFFFFULL, kMpmSync, cppcCpuAction, &action);
	snapshot->online_cpus = count;
	return count;
}

void mpmCppcInitialize(KernelPatcher &patcher) {
	const bool requested = checkKernelArgument(kCppcBootArgument);
	__atomic_store_n(&gCppcOptIn, requested ? 1U : 0U, __ATOMIC_RELEASE);
	if (!requested) return;
	const mach_vm_address_t cpuNumber = patcher.solveSymbol(KernelPatcher::KernelID, "_cpu_number");
	const mach_vm_address_t safeRead = patcher.solveSymbol(KernelPatcher::KernelID, "_rdmsr_carefully");
	const mach_vm_address_t safeWrite = patcher.solveSymbol(KernelPatcher::KernelID, "_wrmsr_carefully");
	const mach_vm_address_t cpuCall = patcher.solveSymbol(KernelPatcher::KernelID, "_mp_cpus_call");
	uint32_t mask = 0;
	if (cpuNumber) mask |= kCppcCpuNumber;
	if (safeRead) mask |= kCppcSafeRead;
	if (safeWrite) mask |= kCppcSafeWrite;
	if (cpuCall) mask |= kCppcCpuCall;
	__atomic_store_n(&gCppcSymbols, mask, __ATOMIC_RELEASE);
	if ((mask & 0xFU) == 0xFU) {
		gCpuNumber = reinterpret_cast<MpmCpuNumber>(cpuNumber);
		gSafeRead = reinterpret_cast<MpmSafeReadMSR>(safeRead);
		gSafeWrite = reinterpret_cast<MpmSafeWriteMSR>(safeWrite);
		gCpuCall = reinterpret_cast<MpmCpuCall>(cpuCall);
	}
	MPM_TRACE("CPPC opt-in=%u symbols=0x%x; no CPPC MSRs read or written during start",
	    requested, mask);
}

IOReturn mpmCppcExternalMethod(IOExternalMethodArguments *arguments) {
	if (!arguments || !arguments->structureInput || !arguments->structureOutput ||
	    arguments->structureInputSize != sizeof(struct mpm_cppc_request) ||
	    arguments->structureOutputSize != sizeof(struct mpm_cppc_snapshot))
		return kIOReturnBadArgument;
	struct mpm_cppc_request request {};
	bcopy(arguments->structureInput, &request, sizeof(request));
	if (request.magic != MPM_CPPC_MAGIC || request.version != MPM_CPPC_VERSION ||
	    request.size != sizeof(request) || request.reserved[0] || request.reserved[1] ||
        (request.profile != MPM_CPPC_PROFILE_CUSTOM && request.epp_value != 0) ||
	    (request.operation > MPM_CPPC_RESTORE_EPP && request.operation != MPM_CPPC_INITIALIZE) ||
	    (request.operation == MPM_CPPC_APPLY_PROFILE && profileEpp(request.profile, request.epp_value) == 0xFFFFFFFFU))
		return kIOReturnBadArgument;

	struct mpm_cppc_snapshot snapshot {};
	snapshot.magic = MPM_CPPC_MAGIC;
	snapshot.version = MPM_CPPC_VERSION;
	snapshot.size = sizeof(snapshot);
	snapshot.operation = request.operation;
	snapshot.profile = request.profile;
	snapshot.expected_cpus = MPM_MAX_LOGICAL_CPUS;
	snapshot.write_enabled = __atomic_load_n(&gCppcOptIn, __ATOMIC_ACQUIRE);
	snapshot.symbols_mask = __atomic_load_n(&gCppcSymbols, __ATOMIC_ACQUIRE);
	for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++)
		snapshot.cpu[i].rollback_result = MPM_CPPC_ROLLBACK_NOT_ATTEMPTED;
	if (!snapshot.write_enabled) snapshot.result = MPM_CPPC_RESULT_OPT_IN_MISSING;
	else if ((snapshot.symbols_mask & 0xFU) != 0xFU || !gCpuCall) snapshot.result = MPM_CPPC_RESULT_SYMBOLS_MISSING;
	else if (__atomic_exchange_n(&gCppcBusy, 1U, __ATOMIC_ACQ_REL)) snapshot.result = MPM_CPPC_RESULT_BUSY;
	else {
		const mt_cpu_features cpu = mt_detect_cpu();
		if (!cpu.amd || cpu.family != 0x17U || cpu.model != 0xA0U ||
		    cpu.logical_id_capacity != MPM_MAX_LOGICAL_CPUS) {
			snapshot.result = MPM_CPPC_RESULT_UNSUPPORTED;
		} else {
			callAll(&snapshot, MPM_CPPC_READ, 0);
			if (!completeCoverage(&snapshot)) {
				snapshot.result = MPM_CPPC_RESULT_CPU_COVERAGE;
			} else if (request.operation == MPM_CPPC_READ) {
				snapshot.result = MPM_CPPC_RESULT_OK;
			} else if (request.operation == MPM_CPPC_INITIALIZE) {
                initializeCppc(&snapshot);
            } else if (gInitializationFailed) {
                snapshot.result = MPM_CPPC_RESULT_PARTIAL_ROLLBACK;
            } else if (!everyCppcCpuEnabled(&snapshot)) {
				snapshot.result = MPM_CPPC_RESULT_CPPC_DISABLED;
			} else {
				bool stateValid = true;
				for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
					const CppcSavedCpu &saved = gSaved[i];
					const uint32_t currentEpp = static_cast<uint32_t>(
					    (snapshot.cpu[i].request & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT);
					const bool alreadyOriginal = request.operation == MPM_CPPC_RESTORE_EPP &&
					    saved.originalValid && saved.apicId == snapshot.cpu[i].apic_id &&
					    currentEpp == saved.originalEpp;
					if (saved.blocked && !alreadyOriginal) {
						snapshot.cpu[i].result = MPM_CPPC_CPU_ROLLBACK_FAILED;
						stateValid = false;
					}
					if (saved.originalValid && !alreadyOriginal &&
					    (saved.apicId != snapshot.cpu[i].apic_id ||
					     currentEpp != (saved.appliedValid ? saved.lastEpp : saved.originalEpp))) {
						snapshot.cpu[i].result = saved.apicId != snapshot.cpu[i].apic_id ?
						    MPM_CPPC_CPU_IDENTITY_CHANGED : MPM_CPPC_CPU_EXTERNAL_CHANGE;
						stateValid = false;
					}
					if (request.operation == MPM_CPPC_RESTORE_EPP && !saved.appliedValid && !alreadyOriginal) {
						snapshot.cpu[i].result = MPM_CPPC_CPU_NO_ORIGINAL;
						stateValid = false;
					}
				}
				if (!stateValid) snapshot.result = MPM_CPPC_RESULT_CPU_ERROR;
				else {
					const uint32_t desired = request.operation == MPM_CPPC_RESTORE_EPP ?
					    0U : profileEpp(request.profile, request.epp_value);
					if (request.operation == MPM_CPPC_APPLY_PROFILE) {
						for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
							if (!gSaved[i].originalValid) {
								gSaved[i].apicId = snapshot.cpu[i].apic_id;
								gSaved[i].originalEpp = static_cast<uint32_t>(
								    (snapshot.cpu[i].request & MPM_CPPC_EPP_MASK) >> MPM_CPPC_EPP_SHIFT);
								gSaved[i].originalValid = 1;
							}
						}
					}
					const uint32_t changed = callAll(&snapshot, request.operation, desired);
					bool allOk = changed == MPM_MAX_LOGICAL_CPUS;
					for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++)
						if (!snapshot.cpu[i].seen || snapshot.cpu[i].result != MPM_CPPC_CPU_OK) allOk = false;
					if (!allOk && request.operation == MPM_CPPC_APPLY_PROFILE) {
						bool anyApplied = false;
						for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++)
							if (gSaved[i].appliedValid) anyApplied = true;
						const uint32_t rolled = anyApplied ?
						    callAll(&snapshot, MPM_CPPC_ROLLBACK, 0) : MPM_MAX_LOGICAL_CPUS;
						bool rollbackOk = rolled == MPM_MAX_LOGICAL_CPUS;
						for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++)
							if (snapshot.cpu[i].rollback_result != MPM_CPPC_CPU_OK) rollbackOk = false;
						snapshot.result = rollbackOk ? MPM_CPPC_RESULT_CPU_ERROR :
						    MPM_CPPC_RESULT_PARTIAL_ROLLBACK;
					} else {
						snapshot.result = allOk ? MPM_CPPC_RESULT_OK : MPM_CPPC_RESULT_CPU_ERROR;
					}
				}
			}
		}
		__atomic_store_n(&gCppcBusy, 0U, __ATOMIC_RELEASE);
	}
	for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
		if (gSaved[i].originalValid && gSaved[i].apicId == snapshot.cpu[i].apic_id) {
			snapshot.cpu[i].original_epp = gSaved[i].originalEpp;
			snapshot.cpu[i].original_epp_valid = 1;
			snapshot.cpu[i].last_epp = gSaved[i].lastEpp;
			snapshot.cpu[i].last_epp_valid = gSaved[i].appliedValid;
		}
	}
	bcopy(&snapshot, arguments->structureOutput, sizeof(snapshot));
	return kIOReturnSuccess;
}

