#include "MendocinoTelemetry.hpp"

OSDefineMetaClassAndStructors(MendocinoTelemetryUserClient, IOUserClient);

IOReturn MendocinoTelemetryUserClient::clientClose(void) {
	terminate();
	return kIOReturnSuccess;
}

IOReturn MendocinoTelemetryUserClient::externalMethod(uint32_t selector,
	    IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch,
	    OSObject *target, void *reference) {
	(void)dispatch;
	(void)target;
	(void)reference;
	if (selector != kSelectorSnapshot || !arguments || !arguments->structureOutput ||
	    !arguments->structureInput || arguments->structureInputSize != sizeof(mt_request) ||
	    arguments->structureOutputSize != sizeof(TelemetrySnapshot)) {
		return kIOReturnBadArgument;
	}
	MendocinoTelemetry *provider = OSDynamicCast(MendocinoTelemetry, getProvider());
	if (!provider) return kIOReturnNotReady;

	TelemetrySnapshot result;
	mt_request request;
	bcopy(arguments->structureInput, &request, sizeof(request));
	IOReturn status = provider->takeSnapshot(request, &result);
	if (status != kIOReturnSuccess) return status;
	bcopy(&result, arguments->structureOutput, sizeof(result));
	return kIOReturnSuccess;
}
