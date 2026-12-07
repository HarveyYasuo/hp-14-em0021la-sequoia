#include "MendocinoPowerManagement.hpp"

#include <Headers/kern_api.hpp>
#include <Headers/kern_patcher.hpp>

static void pluginStart(void) {
	lilu.onPatcherLoadForce([](void *, KernelPatcher &patcher) {
		mpmResolveAndRegister(patcher);
	});
}

PluginConfiguration ADDPR(config) {
	xStringify(PRODUCT_NAME),
	parseModuleVersion(xStringify(MODULE_VERSION)),
	LiluAPI::AllowNormal,
	nullptr, 0,
	nullptr, 0,
	nullptr, 0,
	KernelVersion::Sequoia,
	KernelVersion::Sequoia,
	pluginStart
};

