#ifndef MENDOCINO_POWER_MANAGEMENT_HPP
#define MENDOCINO_POWER_MANAGEMENT_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <Headers/kern_api.hpp>
#include <Headers/plugin_start.hpp>
#include <i386/pmCPU.h>

#include "../Shared/IdleProtocol.h"

#define MPM_TRACE(fmt, ...) printf("MendocinoPowerManagement: " fmt "\n", ##__VA_ARGS__)

class MendocinoPowerManagementUserClient;

class MendocinoPowerManagement : public IOService {
	OSDeclareDefaultStructors(MendocinoPowerManagement);
public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
	    OSDictionary *properties,
	    LIBKERN_RETURNS_RETAINED IOUserClient **handler) APPLE_KEXT_OVERRIDE;
	void copyIdleSnapshot(struct mpm_idle_snapshot *snapshot);
};

class MendocinoPowerManagementUserClient : public IOUserClient {
	OSDeclareDefaultStructors(MendocinoPowerManagementUserClient);
public:
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
	    IOExternalMethodDispatch *dispatch = nullptr, OSObject *target = nullptr,
	    void *reference = nullptr) APPLE_KEXT_OVERRIDE;
};

void mpmResolveAndRegister(KernelPatcher &patcher);
void mpmCopySnapshot(struct mpm_idle_snapshot *snapshot);
void mpmCppcInitialize(KernelPatcher &patcher);
IOReturn mpmCppcExternalMethod(IOExternalMethodArguments *arguments);

#endif

