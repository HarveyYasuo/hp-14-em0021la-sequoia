#include "MendocinoPowerManagement.hpp"

OSDefineMetaClassAndStructors(MendocinoPowerManagementUserClient, IOUserClient);

IOReturn MendocinoPowerManagementUserClient::clientClose(void) {
	terminate();
	return kIOReturnSuccess;
}

IOReturn MendocinoPowerManagementUserClient::externalMethod(uint32_t selector,
	    IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch,
	    OSObject *target, void *reference) {
	(void)dispatch;
	(void)target;
	(void)reference;
	if (selector == MPM_SELECTOR_CPPC)
		return mpmCppcExternalMethod(arguments);
	if (selector != MPM_SELECTOR_STATUS || !arguments || !arguments->structureOutput ||
	    arguments->structureInputSize != 0 ||
	    arguments->structureOutputSize != sizeof(struct mpm_idle_snapshot))
		return kIOReturnBadArgument;
	MendocinoPowerManagement *provider = OSDynamicCast(MendocinoPowerManagement, getProvider());
	if (!provider) return kIOReturnNotReady;
	struct mpm_idle_snapshot snapshot;
	provider->copyIdleSnapshot(&snapshot);
	bcopy(&snapshot, arguments->structureOutput, sizeof(snapshot));
	return kIOReturnSuccess;
}

