#ifndef MENDOCINO_TELEMETRY_HPP
#define MENDOCINO_TELEMETRY_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <Headers/plugin_start.hpp>
#include <sys/systm.h>

#define MT_TRACE(fmt, ...) printf("MendocinoTelemetry: " fmt "\n", ##__VA_ARGS__)
#include "../Shared/TelemetryProtocol.h"

using TelemetrySnapshot = mt_snapshot;
using TelemetryCpuSample = mt_cpu_sample;
static const uint32_t kTelemetryMagic = MT_TELEMETRY_MAGIC;
static const uint32_t kTelemetryVersion = MT_TELEMETRY_VERSION;
static const uint32_t kMaxLogicalCPUs = MT_MAX_LOGICAL_CPUS;
static const uint32_t kSelectorSnapshot = MT_SELECTOR_SNAPSHOT;
static const uint32_t kStatusOK = MT_STATUS_OK;
static const uint32_t kStatusUnsupportedCPU = MT_STATUS_UNSUPPORTED_CPU;
static const uint32_t kStatusNoMSRFeature = MT_STATUS_NO_MSR_FEATURE;
static const uint32_t kStatusNoCPUIndex = MT_STATUS_NO_CPU_INDEX;

class MendocinoTelemetry;

using CpuNumberFunction = int (*)(void);
using PreemptionFunction = void (*)(void);
using SafeReadMSRFunction = int (*)(uint32_t, uint32_t *, uint32_t *);
extern CpuNumberFunction gCpuNumber;
extern PreemptionFunction gDisablePreemption;
extern PreemptionFunction gEnablePreemption;
extern SafeReadMSRFunction gSafeReadMSR;
extern bool gKernelSymbolsReady;

class MendocinoTelemetryUserClient : public IOUserClient {
	OSDeclareDefaultStructors(MendocinoTelemetryUserClient);
public:
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
	    IOExternalMethodDispatch *dispatch = NULL, OSObject *target = NULL,
	    void *reference = NULL) APPLE_KEXT_OVERRIDE;
};

class MendocinoTelemetry : public IOService {
	OSDeclareDefaultStructors(MendocinoTelemetry);
public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
	    OSDictionary *properties, LIBKERN_RETURNS_RETAINED IOUserClient **handler) APPLE_KEXT_OVERRIDE;
	IOReturn takeSnapshot(const mt_request &request, TelemetrySnapshot *snapshot);
};

#endif
