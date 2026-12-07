// Publishes the Mendocino Tctl cache through the VirtualSMC 1.3.8 plugin API.
#include "rmb.hpp"
#include <sys/errno.h>
#include <libkern/OSByteOrder.h>
#include <VirtualSMCSDK/kern_vsmcapi.hpp>

namespace {
enum SmcState : uint8_t { Off, Waiting, Submitting, Published, Failed };
uint8_t gSmcState;
constexpr auto Key = SMC_MAKE_IDENTIFIER('T', 'C', '0', 'E');

class TctlValue final : public VirtualSMCValue {
	SMC_RESULT readAccess() override {
		uint16_t value;
		if (!thermalCachedSp78(value))
			return SmcNotReadable;
		OSWriteBigInt16(data, 0, value);
		return SmcSuccess;
	}
};

VirtualSMCAPI::Plugin *gPlugin;

bool submitTctl(void *, void *, IOService *smc, IONotifier *) {
	if (!smc)
		return false;
	uint8_t state = SmcState::Waiting;
	if (!__atomic_compare_exchange_n(&gSmcState, &state, SmcState::Submitting, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		return state == SmcState::Published;
	auto result = smc->callPlatformFunction(VirtualSMCAPI::SubmitPlugin, true, smc, gPlugin, nullptr, nullptr);
	state = result == kIOReturnSuccess ? SmcState::Published :
	        result == kIOReturnUnsupported ? SmcState::Waiting : SmcState::Failed;
	__atomic_store_n(&gSmcState, state, __ATOMIC_RELEASE);
	LOG("thermal: VirtualSMC TC0E submission result 0x%x", result);
	return result == kIOReturnSuccess;
}
}  // namespace

const char *thermalSmcStatus() {
	switch (__atomic_load_n(&gSmcState, __ATOMIC_ACQUIRE)) {
		case SmcState::Off: return "off";
		case SmcState::Waiting: return "waiting";
		case SmcState::Submitting: return "submitting";
		case SmcState::Published: return "TC0E";
		case SmcState::Failed: return "failed";
	}
	return "failed";
}

int thermalPublishSmc() {
	uint8_t state = SmcState::Off;
	if (!__atomic_compare_exchange_n(&gSmcState, &state, SmcState::Submitting, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		return EALREADY;
	gPlugin = new VirtualSMCAPI::Plugin {"MendocinoTctl", 100, VirtualSMCAPI::Version, {}, {}};
	auto value = gPlugin ? new TctlValue : nullptr;
	// readAccess rejects an empty/expired cache. The initial backing bytes are private.
	if (!value || !value->init(nullptr, 2, SmcKeyTypeSp78, SMC_KEY_ATTRIBUTE_READ)) {
		delete value;
		delete gPlugin;
		gPlugin = nullptr;
		__atomic_store_n(&gSmcState, SmcState::Failed, __ATOMIC_RELEASE);
		return ENOMEM;
	}
	if (!VirtualSMCAPI::addKey(Key, gPlugin->data, value)) {
		delete gPlugin;
		gPlugin = nullptr;
		__atomic_store_n(&gSmcState, SmcState::Failed, __ATOMIC_RELEASE);
		return ENOMEM;
	}
	// One key is already sorted. Both its value and gPlugin live for the boot.
	__atomic_store_n(&gSmcState, SmcState::Waiting, __ATOMIC_RELEASE);
	if (!VirtualSMCAPI::registerHandler(submitTctl, nullptr)) {
		__atomic_store_n(&gSmcState, SmcState::Failed, __ATOMIC_RELEASE);
		return EIO;
	}
	return __atomic_load_n(&gSmcState, __ATOMIC_ACQUIRE) == SmcState::Failed ? EIO : 0;
}
