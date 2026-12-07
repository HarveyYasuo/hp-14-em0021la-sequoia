#include "MendocinoTelemetry.hpp"

#include <Headers/kern_api.hpp>
#include <Headers/kern_patcher.hpp>

CpuNumberFunction gCpuNumber = nullptr;
PreemptionFunction gDisablePreemption = nullptr;
PreemptionFunction gEnablePreemption = nullptr;
SafeReadMSRFunction gSafeReadMSR = nullptr;
bool gKernelSymbolsReady = false;

static const char *disableArgs[] = { "-mendocinotelemetryoff" };

static void pluginStart(void) {
	lilu.onPatcherLoadForce([](void *, KernelPatcher &patcher) {
		mach_vm_address_t cpuNumber = patcher.solveSymbol(KernelPatcher::KernelID, "_cpu_number");
		mach_vm_address_t disablePreemption = patcher.solveSymbol(KernelPatcher::KernelID, "__disable_preemption");
		mach_vm_address_t enablePreemption = patcher.solveSymbol(KernelPatcher::KernelID, "__enable_preemption");
		mach_vm_address_t safeRead = patcher.solveSymbol(KernelPatcher::KernelID, "_rdmsr_carefully");
		if (!cpuNumber || !disablePreemption || !enablePreemption || !safeRead) {
			MT_TRACE("disabled: KernelPatcher could not resolve cpu_number=%d disable=%d enable=%d rdmsr_carefully=%d",
			    cpuNumber != 0, disablePreemption != 0, enablePreemption != 0, safeRead != 0);
			return;
		}
		gCpuNumber = reinterpret_cast<CpuNumberFunction>(cpuNumber);
		gDisablePreemption = reinterpret_cast<PreemptionFunction>(disablePreemption);
		gEnablePreemption = reinterpret_cast<PreemptionFunction>(enablePreemption);
		gSafeReadMSR = reinterpret_cast<SafeReadMSRFunction>(safeRead);
		__atomic_store_n(&gKernelSymbolsReady, true, __ATOMIC_RELEASE);
		MT_TRACE("resolved via Lilu: CPU identity, preemption pair, safe MSR reader");
	});
}

PluginConfiguration ADDPR(config) {
	xStringify(PRODUCT_NAME),
	parseModuleVersion(xStringify(MODULE_VERSION)),
	LiluAPI::AllowNormal | LiluAPI::AllowSafeMode | LiluAPI::AllowInstallerRecovery,
	disableArgs, arrsize(disableArgs),
	nullptr, 0,
	nullptr, 0,
	KernelVersion::Sequoia,
	KernelVersion::Sequoia,
	pluginStart
};
