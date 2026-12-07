#include "MendocinoTelemetry.hpp"
#include "../Shared/MendocinoCpu.h"

#include <i386/proc_reg.h>
#include <mach/mach_time.h>

static const uint32_t kMSRMPERF = 0xE7;
static const uint32_t kMSRAPERF = 0xE8;
static const uint32_t kFlagSafeProbePassed = 1U << 0;
static const uint32_t kFlagSafePairedRead = MT_CPU_SAFE_PAIRED_READ;

static bool gSampleBusy;

static bool readCounter(uint32_t msr, uint64_t &value) {
	uint32_t lo = 0, hi = 0;
	if (gSafeReadMSR(msr, &lo, &hi) != 0)
		return false;
	value = (static_cast<uint64_t>(hi) << 32) | lo;
	return true;
}

static uint64_t readTSCOrdered(void) {
	uint32_t lo, hi;
	__asm__ volatile("lfence; rdtsc; lfence" : "=a"(lo), "=d"(hi) : : "memory");
	return ((uint64_t)hi << 32) | lo;
}

static void sampleCurrentCPU(const mt_request &request, TelemetryCpuSample &out) {
	const int cpu = gCpuNumber();
	if (cpu < 0 || static_cast<uint32_t>(cpu) >= kMaxLogicalCPUs) {
		out.status = kStatusNoCPUIndex;
		return;
	}
	out.cpu_index = static_cast<uint32_t>(cpu);
	out.initial_apic_id = mt_cpuid_read(1, 0).b >> 24;
	if (request.expected_cpu != MT_CPU_CURRENT &&
	    (out.cpu_index != request.expected_cpu || out.initial_apic_id != request.expected_apic)) {
		out.status = MT_STATUS_WRONG_CPU;
		return;
	}

	const uint64_t before = mach_absolute_time();
	if (!readCounter(kMSRMPERF, out.mperf)) {
		out.status = MT_STATUS_MPERF_FAILED;
		return;
	}
	if (!readCounter(kMSRAPERF, out.aperf)) {
		out.status = MT_STATUS_APERF_FAILED;
		return;
	}
	out.tsc = readTSCOrdered();
	const uint64_t after = mach_absolute_time();
	out.mach_time = before + (after - before) / 2;
	out.flags = kFlagSafeProbePassed | kFlagSafePairedRead;
	out.status = kStatusOK;
}

OSDefineMetaClassAndStructors(MendocinoTelemetry, IOService);

bool MendocinoTelemetry::start(IOService *provider) {
	if (checkKernelArgument("-mendocinotelemetryoff")) {
		MT_TRACE("frequency service disabled by boot argument");
		return false;
	}
	if (!IOService::start(provider)) {
		MT_TRACE("frequency service provider start failed");
		return false;
	}

	const auto f = mt_detect_cpu();
	setProperty("MendocinoTelemetryVersion", "0.1.1");
	setProperty("MendocinoTelemetrySupported", f.amd && f.family == 0x17 && f.model == 0xA0 && f.msr && f.eff_freq);
	setProperty("MendocinoTelemetryFamily", f.family, 32);
	setProperty("MendocinoTelemetryModel", f.model, 32);
	setProperty("MendocinoTelemetryEffFreq", f.eff_freq != 0);
	setProperty("MendocinoTelemetryInvariantTSC", f.invariant_tsc != 0);
	setProperty("MendocinoTelemetryLogicalCPUCount", f.logical_id_capacity, 32);
	registerService();
	MT_TRACE("service registered; CPUID EffFreq=%u, MSR=%u, logical capacity=%u, helpers=%s",
	    f.eff_freq, f.msr, f.logical_id_capacity,
	    __atomic_load_n(&gKernelSymbolsReady, __ATOMIC_ACQUIRE) ? "resolved" : "pending");
	return true;
}

IOReturn MendocinoTelemetry::newUserClient(task_t owningTask, void *securityID,
	    UInt32 type, OSDictionary *properties,
	    LIBKERN_RETURNS_RETAINED IOUserClient **handler) {
	if (!handler || type != 0) return kIOReturnBadArgument;
	*handler = nullptr;
	if (IOUserClient::clientHasPrivilege(securityID, kIOClientPrivilegeAdministrator) != kIOReturnSuccess)
		return kIOReturnNotPermitted;

	MendocinoTelemetryUserClient *client = new MendocinoTelemetryUserClient;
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
	MT_TRACE("manual client started");
	return kIOReturnSuccess;
}

IOReturn MendocinoTelemetry::takeSnapshot(const mt_request &request, TelemetrySnapshot *snapshot) {
	if (!snapshot || (request.expected_cpu != MT_CPU_CURRENT &&
	                  (request.expected_cpu >= kMaxLogicalCPUs || request.expected_apic > 255)))
		return kIOReturnBadArgument;
	if (!__atomic_load_n(&gKernelSymbolsReady, __ATOMIC_ACQUIRE)) {
		MT_TRACE("manual sample refused: kernel helpers unavailable");
		return kIOReturnNotReady;
	}
	if (__atomic_test_and_set(&gSampleBusy, __ATOMIC_ACQUIRE)) {
		MT_TRACE("manual sample refused: another sample is active");
		return kIOReturnBusy;
	}

	bzero(snapshot, sizeof(*snapshot));
	snapshot->magic = kTelemetryMagic;
	snapshot->version = kTelemetryVersion;
	snapshot->size = sizeof(*snapshot);
	const auto f = mt_detect_cpu();
	snapshot->family = f.family;
	snapshot->model = f.model;
	snapshot->stepping = f.stepping;
	snapshot->logical_cpu_count = f.logical_id_capacity;
	snapshot->has_msr_feature = f.msr;
	snapshot->invariant_tsc = f.invariant_tsc;
	snapshot->eff_freq = f.eff_freq;
	snapshot->leaf6_ecx = f.leaf6_ecx;

	if (!f.amd || f.family != 0x17 || f.model != 0xA0)
		snapshot->status = kStatusUnsupportedCPU;
	else if (!f.msr)
		snapshot->status = kStatusNoMSRFeature;
	else if (!f.eff_freq)
		snapshot->status = MT_STATUS_NO_EFF_FREQ;
	else if (f.logical_id_capacity != kMaxLogicalCPUs)
		snapshot->status = kStatusNoCPUIndex;
	if (snapshot->status != kStatusOK) {
		__atomic_clear(&gSampleBusy, __ATOMIC_RELEASE);
		MT_TRACE("manual sample refused by CPUID gate: status=%u", snapshot->status);
		return kIOReturnSuccess;
	}

	MT_TRACE("manual sample entering local CPU section; requested cpu=%u apic=%u",
	    request.expected_cpu, request.expected_apic);
	// This section runs on the caller's CPU and never calls back into IOKit.
	gDisablePreemption();
	sampleCurrentCPU(request, snapshot->cpu);
	gEnablePreemption();

	snapshot->status = snapshot->cpu.status;
	__atomic_clear(&gSampleBusy, __ATOMIC_RELEASE);
	MT_TRACE("manual sample returned cpu=%u apic=%u status=%u paired=%u",
	    snapshot->cpu.cpu_index, snapshot->cpu.initial_apic_id, snapshot->status,
	    (snapshot->cpu.flags & kFlagSafePairedRead) != 0);
	if (snapshot->status == kStatusOK)
		MT_TRACE("manual counters CPU=%u APIC=%u APERF=%llu MPERF=%llu TSC=%llu Mach=%llu",
		    snapshot->cpu.cpu_index, snapshot->cpu.initial_apic_id, snapshot->cpu.aperf,
		    snapshot->cpu.mperf, snapshot->cpu.tsc, snapshot->cpu.mach_time);
	return kIOReturnSuccess;
}
