#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../Shared/IdleProtocol.h"
#include "../Shared/CppcAutomaticPolicy.h"
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

static const char *stateName(uint32_t state) {
	switch (state) {
		case MPM_STATE_DISABLED: return "disabled";
		case MPM_STATE_PENDING: return "pending";
		case MPM_STATE_SYMBOLS_MISSING: return "symbols-missing";
		case MPM_STATE_UNSUPPORTED_CPU: return "unsupported-cpu";
		case MPM_STATE_EXISTING_OWNER: return "existing-provider";
		case MPM_STATE_CALLBACK_MISSING: return "callback-missing";
		case MPM_STATE_REGISTERED: return "registered";
		case MPM_STATE_REGISTRATION_MISMATCH: return "registration-mismatch";
		case MPM_STATE_LATE_INIT: return "late-init-refused";
		default: return "unknown";
	}
}

static const char *modeName(uint32_t mode) {
	switch (mode) {
		case MPM_MODE_DISABLED: return "disabled";
		case MPM_MODE_HLT: return "hlt";
		case MPM_MODE_C1_MWAIT: return "c1-mwait";
		case MPM_MODE_HLT_C1_UNSUPPORTED: return "hlt-c1-unsupported";
		case MPM_MODE_HLT_ARGUMENT_CONFLICT: return "hlt-argument-conflict";
		case MPM_MODE_C2_SYSTEMIO: return "c2-systemio";
		case MPM_MODE_C2_C1_FALLBACK: return "c2-requested-c1-fallback";
		default: return "unknown";
	}
}

static const char *cppcResultName(uint32_t result) {
	switch (result) {
		case MPM_CPPC_RESULT_OK: return "ok";
		case MPM_CPPC_RESULT_OPT_IN_MISSING: return "boot-arg-missing";
		case MPM_CPPC_RESULT_SYMBOLS_MISSING: return "safe-kernel-symbol-missing";
		case MPM_CPPC_RESULT_BUSY: return "operation-busy";
		case MPM_CPPC_RESULT_CPU_COVERAGE: return "not-all-eight-cpus-readable";
		case MPM_CPPC_RESULT_UNSUPPORTED: return "unsupported-cpu";
		case MPM_CPPC_RESULT_CPPC_DISABLED: return "cppc-not-enabled-on-every-cpu";
		case MPM_CPPC_RESULT_CPU_ERROR: return "cpu-operation-failed";
		case MPM_CPPC_RESULT_PARTIAL_ROLLBACK: return "partial-rollback";
		default: return "unknown";
	}
}

static const char *cppcCpuResultName(uint32_t result) {
	switch (result) {
		case MPM_CPPC_CPU_OK: return "ok";
		case MPM_CPPC_CPU_UNSUPPORTED: return "unsupported";
		case MPM_CPPC_CPU_READ_CAP1_FAILED: return "safe-read-cap1-failed";
		case MPM_CPPC_CPU_READ_ENABLE_FAILED: return "safe-read-enable-failed";
		case MPM_CPPC_CPU_READ_REQUEST_FAILED: return "safe-read-request-failed";
		case MPM_CPPC_CPU_DISABLED: return "cppc-disabled";
		case MPM_CPPC_CPU_IDENTITY_CHANGED: return "cpu-identity-changed";
		case MPM_CPPC_CPU_EXTERNAL_CHANGE: return "request-changed-externally";
		case MPM_CPPC_CPU_NO_ORIGINAL: return "no-saved-original";
		case MPM_CPPC_CPU_WRITE_FAILED: return "safe-write-failed";
		case MPM_CPPC_CPU_VERIFY_FAILED: return "readback-verification-failed";
		case MPM_CPPC_CPU_ROLLBACK_FAILED: return "rollback-failed";
		default: return "unknown";
	}
}

static const char *cppcProfileName(uint32_t profile) {
	switch (profile) {
		case MPM_CPPC_PROFILE_PERFORMANCE: return "performance";
		case MPM_CPPC_PROFILE_BALANCED: return "balanced";
		case MPM_CPPC_PROFILE_EFFICIENCY: return "efficiency";
		case MPM_CPPC_PROFILE_BALANCED_EFFICIENCY: return "balanced-efficiency";
		case MPM_CPPC_PROFILE_CUSTOM: return "custom";
		default: return "none";
	}
}

static bool autoConfigurationEnabled(void) {
    struct stat st;
    const char *paths[] = {"/Library/PrivilegedHelperTools",
        "/Library/PrivilegedHelperTools/com.hkvm.mendocino-telemetry",
        "/Library/PrivilegedHelperTools/com.hkvm.mendocino-telemetry/enable-cppc-auto"};
    for (unsigned i=0; i<3; ++i) {
        if (lstat(paths[i], &st) || st.st_uid != 0 || (st.st_mode & 022) ||
            (i<2 ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode))) return false;
    }
    return geteuid() == 0;
}
static bool noSystemSleepSinceBoot(void) {
    struct timeval boot={0}, slept={0}, woke={0};
    size_t n=sizeof(boot);
    if (sysctlbyname("kern.boottime", &boot, &n, NULL, 0) || n!=sizeof(boot) || !boot.tv_sec) return false;
    n=sizeof(slept);
    if (sysctlbyname("kern.sleeptime", &slept, &n, NULL, 0) || n!=sizeof(slept)) return false;
    n=sizeof(woke);
    if (sysctlbyname("kern.waketime", &woke, &n, NULL, 0) || n!=sizeof(woke)) return false;
    return slept.tv_sec < boot.tv_sec && woke.tv_sec < boot.tv_sec;
}
static bool automaticExchange(io_connect_t c, uint32_t op, struct mpm_cppc_snapshot *s) {
    struct mpm_cppc_request r = {0};
    r.magic=MPM_CPPC_MAGIC; r.version=MPM_CPPC_VERSION; r.size=sizeof(r);
    r.operation=op; r.profile=0xffffffffU;
    memset(s, 0, sizeof(*s)); size_t size=sizeof(*s);
    return IOConnectCallStructMethod(c, MPM_SELECTOR_CPPC, &r, sizeof(r), s, &size)==KERN_SUCCESS &&
        size==sizeof(*s) && s->magic==MPM_CPPC_MAGIC && s->version==MPM_CPPC_VERSION && s->size==sizeof(*s);
}
static int automaticCppc(io_connect_t c) {
    struct mpm_cppc_snapshot s;
    if (!autoConfigurationEnabled() || !automaticExchange(c, MPM_CPPC_READ, &s)) return 1;
    enum mpm_auto_decision d=mpmAutoDecision(&s);
    if (d==MPM_AUTO_KEEP) { puts("cppc-auto: already enabled/coherent; preserved all EPP values"); return 0; }
    if (d!=MPM_AUTO_INITIALIZE || !autoConfigurationEnabled() || !noSystemSleepSinceBoot()) {
        puts("cppc-auto: mixed/unexpected configuration; no writes"); return 1;
    }
    puts("cppc-auto: one initialization requested; ENABLE cannot be cleared"); fflush(stdout);
    if (!automaticExchange(c, MPM_CPPC_INITIALIZE, &s) || s.result!=MPM_CPPC_RESULT_OK) {
        puts("cppc-auto: uncertain/partial initialization; no retry"); return 1;
    }
    if (!automaticExchange(c, MPM_CPPC_READ, &s) || mpmAutoDecision(&s)!=MPM_AUTO_KEEP) {
        puts("cppc-auto: post-read failed; no retry"); return 1;
    }
    for (unsigned i=0;i<8;++i) if (((s.cpu[i].request >> 24)&255)!=128) {
        puts("cppc-auto: unexpected post-initialization EPP; no retry"); return 1;
    }
    puts("cppc-auto: verified 8/8 ENABLE=1 min=16 max=166 desired=0 EPP=128"); return 0;
}

static int runCppcCommand(int argc, char **argv) {
	struct mpm_cppc_request request;
	memset(&request, 0, sizeof(request));
	request.magic = MPM_CPPC_MAGIC;
	request.version = MPM_CPPC_VERSION;
	request.size = sizeof(request);
	request.operation = MPM_CPPC_READ;
	request.profile = 0xFFFFFFFFU;
	if (argc == 2 && strcmp(argv[1], "--cppc-auto") == 0) {
        /* operation is selected only after the read-only policy check below */
    } else if (argc == 2 && strcmp(argv[1], "--cppc-status") == 0) {
		request.operation = MPM_CPPC_READ;
	} else if (argc == 2 && strcmp(argv[1], "--cppc-initialize") == 0) {
        request.operation = MPM_CPPC_INITIALIZE;
    } else if (argc == 2 && strcmp(argv[1], "--cppc-restore") == 0) {
		request.operation = MPM_CPPC_RESTORE_EPP;
	} else if (argc == 3 && strcmp(argv[1], "--cppc-epp") == 0) {
        const size_t length = strlen(argv[2]);
        if (length == 0 || length > 3) {
            fprintf(stderr, "EPP must be decimal 0..255\n"); return 64;
        }
        uint32_t value = 0;
        for (size_t i = 0; i < length; ++i) {
            if (argv[2][i] < '0' || argv[2][i] > '9') {
                fprintf(stderr, "EPP must be decimal 0..255\n"); return 64;
            }
            value = value * 10U + (uint32_t)(argv[2][i] - '0');
        }
        if (value > 255U) { fprintf(stderr, "EPP must be decimal 0..255\n"); return 64; }
        request.operation = MPM_CPPC_APPLY_PROFILE;
        request.profile = MPM_CPPC_PROFILE_CUSTOM;
        request.epp_value = value;
    } else if (argc == 3 && strcmp(argv[1], "--cppc-profile") == 0) {
		request.operation = MPM_CPPC_APPLY_PROFILE;
		if (strcmp(argv[2], "performance") == 0)
			request.profile = MPM_CPPC_PROFILE_PERFORMANCE;
		else if (strcmp(argv[2], "balanced") == 0)
			request.profile = MPM_CPPC_PROFILE_BALANCED;
		else if (strcmp(argv[2], "balanced-efficiency") == 0)
            request.profile = MPM_CPPC_PROFILE_BALANCED_EFFICIENCY;
		else if (strcmp(argv[2], "efficiency") == 0)
			request.profile = MPM_CPPC_PROFILE_EFFICIENCY;
		else {
			fprintf(stderr, "profile must be performance, balanced, balanced-efficiency, or efficiency\n");
			return 64;
		}
	} else {
		fprintf(stderr, "usage: %s --cppc-status | --cppc-initialize (write-once ENABLE) | --cppc-profile performance|balanced|balanced-efficiency|efficiency | --cppc-epp 0..255 | --cppc-restore\n", argv[0]);
		return 64;
	}

	io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault,
	    IOServiceMatching("MendocinoPowerManagement"));
	if (!service) {
		fprintf(stderr, "MendocinoPowerManagement service not found\n");
		return 69;
	}
	io_connect_t connection = IO_OBJECT_NULL;
	kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
	IOObjectRelease(service);
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "IOServiceOpen failed: 0x%x (run as root)\n", kr);
		return 77;
	}
	if (argc == 2 && strcmp(argv[1], "--cppc-auto") == 0) {
        int result=automaticCppc(connection); IOServiceClose(connection); return result;
    }
	struct mpm_cppc_snapshot snapshot;
	memset(&snapshot, 0, sizeof(snapshot));
	size_t outputSize = sizeof(snapshot);
	kr = IOConnectCallStructMethod(connection, MPM_SELECTOR_CPPC,
	    &request, sizeof(request), &snapshot, &outputSize);
	IOServiceClose(connection);
	if (kr != KERN_SUCCESS || outputSize != sizeof(snapshot) ||
	    snapshot.magic != MPM_CPPC_MAGIC || snapshot.version != MPM_CPPC_VERSION ||
	    snapshot.size != sizeof(snapshot)) {
		fprintf(stderr, "CPPC query failed: kr=0x%x size=%zu\n", kr, outputSize);
		return 70;
	}

	printf("CPPC backend=AMD-MSR opt-in=%u symbols=0x%x result=%s operation=%u profile=%s CPUs=%u/%u\n",
	    snapshot.write_enabled, snapshot.symbols_mask, cppcResultName(snapshot.result),
	    snapshot.operation, cppcProfileName(snapshot.profile), snapshot.online_cpus,
	    snapshot.expected_cpus);
	puts("CPU APIC CPUID CPPC-enable highest nominal lowest-nonlinear lowest desired minimum maximum EPP status original last result rollback");
	for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
		const struct mpm_cppc_cpu *c = &snapshot.cpu[i];
		const uint32_t req = (uint32_t)c->request;
		const uint32_t epp = (req >> MPM_CPPC_EPP_SHIFT) & 0xFFU;
		printf("%3u %4u %5u %11u %7u %7u %15u %6u %7u %7u %7u %3u ",
		    c->logical_cpu, c->apic_id, c->cpuid_cppc,
		    (c->enable & 1U) ? 1U : 0U,
		    (uint32_t)((c->cap1 >> 24) & 0xFFU),
		    (uint32_t)((c->cap1 >> 16) & 0xFFU),
		    (uint32_t)((c->cap1 >> 8) & 0xFFU),
		    (uint32_t)(c->cap1 & 0xFFU),
		    (req >> 16) & 0xFFU, (req >> 8) & 0xFFU,
		    req & 0xFFU, epp);
		if (c->status_msr_valid) printf("0x%016llx ", (unsigned long long)c->status);
		else printf("unavailable ");
		if (c->original_epp_valid) printf("0x%02x ", c->original_epp);
		else printf("-- ");
		if (c->last_epp_valid) printf("0x%02x ", c->last_epp);
		else printf("-- ");
		if (c->rollback_result == MPM_CPPC_ROLLBACK_NOT_ATTEMPTED)
			printf("%s rollback=--\n", cppcCpuResultName(c->result));
		else
			printf("%s rollback=%s\n", cppcCpuResultName(c->result),
			    cppcCpuResultName(c->rollback_result));
	}
	return snapshot.result == MPM_CPPC_RESULT_OK ? 0 : 1;
}

int main(int argc, char **argv) {
	if (argc >= 2 && strncmp(argv[1], "--cppc-", 7) == 0)
		return runCppcCommand(argc, argv);
	bool json = false;
	if (argc == 2 && strcmp(argv[1], "--json") == 0) json = true;
	else if (argc != 1) {
		fprintf(stderr, "usage: %s [--json]\n", argv[0]);
		return 64;
	}

	io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault,
	    IOServiceMatching("MendocinoPowerManagement"));
	if (!service) {
		fprintf(stderr, "MendocinoPowerManagement service not found\n");
		return 69;
	}
	io_connect_t connection = IO_OBJECT_NULL;
	kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
	IOObjectRelease(service);
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "IOServiceOpen failed: 0x%x\n", kr);
		return 77;
	}

	struct mpm_idle_snapshot snapshot;
	size_t outputSize = sizeof(snapshot);
	kr = IOConnectCallStructMethod(connection, MPM_SELECTOR_STATUS, NULL, 0,
	    &snapshot, &outputSize);
	IOServiceClose(connection);
	if (kr != KERN_SUCCESS || outputSize != sizeof(snapshot) ||
	    snapshot.magic != MPM_IDLE_MAGIC || snapshot.version != MPM_IDLE_VERSION ||
	    snapshot.size != sizeof(snapshot)) {
		fprintf(stderr, "status query failed: kr=0x%x size=%zu\n", kr, outputSize);
		return 70;
	}

	if (json) {
		printf("{\"state\":\"%s\",\"mode\":\"%s\",\"c1_requested\":%u,"
		    "\"c1_boot_capability_mask\":%u,\"c1_boot_min_monitor_line\":%u,"
		    "\"c1_boot_max_monitor_line\":%u,\"c1_boot_substates\":%u,"
		    "\"c2_requested\":%u,\"c2_boot_capability_mask\":%u,"
		    "\"c2_callback_mask\":%u,\"c2_runtime_enabled\":%u,"
		    "\"c2_boot_fallback_reason\":%u,\"symbols_mask\":%u,"
		    "\"pm_dispatch_present\":%u,\"pm_init_done\":%u,\"owns_dispatch\":%u,"
		    "\"logical_cpu_count\":%u,\"abi_version\":%u,"
		    "\"invalid_cpu_index\":%llu,\"invalid_exit_idle_cpu\":%llu,\"cpus\":[",
		    stateName(snapshot.state), modeName(snapshot.mode), snapshot.c1_requested,
		    snapshot.c1_boot_capability_mask, snapshot.c1_boot_min_monitor_line,
		    snapshot.c1_boot_max_monitor_line, snapshot.c1_boot_substates,
		    snapshot.c2_requested, snapshot.c2_boot_capability_mask, snapshot.c2_callback_mask,
		    snapshot.c2_runtime_enabled, snapshot.c2_boot_fallback_reason,
		    snapshot.symbols_mask, snapshot.pm_dispatch_present, snapshot.pm_init_done,
		    snapshot.owns_dispatch, snapshot.logical_cpu_count, snapshot.abi_version,
		    (unsigned long long)snapshot.invalid_cpu_index,
		    (unsigned long long)snapshot.invalid_exit_idle_cpu);
		for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
			const struct mpm_cpu_counters *c = &snapshot.cpu[i];
			if (i) putchar(',');
			printf("{\"cpu\":%u,\"c1_capability_mask\":%u,\"c1_capability_checked\":%u,"
			    "\"entries\":%llu,\"returns\":%llu,\"hlt_entries\":%llu,"
			    "\"mwait_entries\":%llu,\"mwait_skipped\":%llu,"
			    "\"elapsed_tsc_ticks\":%llu,\"hlt_elapsed_tsc_ticks\":%llu,"
			    "\"mwait_elapsed_tsc_ticks\":%llu,\"c2_capability_mask\":%u,"
			    "\"c2_capability_checked\":%u,\"c2_entries\":%llu,"
			    "\"c2_returns\":%llu,\"c2_elapsed_ns\":%llu,"
			    "\"c2_duration_invalid\":%llu,\"c2_fallback_pending_interrupt\":%llu,"
			    "\"c2_fallback_deadline_near\":%llu,\"c2_fallback_timebase\":%llu,"
			    "\"c2_fallback_context\":%llu,\"c2_fallback_wake_sequence\":%llu,"
			    "\"c2_fallback_arat\":%llu}",
			    c->logical_cpu, c->c1_capability_mask, c->c1_capability_checked,
			    (unsigned long long)c->entries, (unsigned long long)c->returns,
			    (unsigned long long)c->hlt_entries, (unsigned long long)c->mwait_entries,
			    (unsigned long long)c->mwait_skipped, (unsigned long long)c->elapsed_tsc_ticks,
			    (unsigned long long)c->hlt_elapsed_tsc_ticks,
			    (unsigned long long)c->mwait_elapsed_tsc_ticks, c->c2_capability_mask,
			    c->c2_capability_checked, (unsigned long long)c->c2_entries,
			    (unsigned long long)c->c2_returns, (unsigned long long)c->c2_elapsed_ns,
			    (unsigned long long)c->c2_duration_invalid,
			    (unsigned long long)c->c2_fallback_pending_interrupt,
			    (unsigned long long)c->c2_fallback_deadline_near,
			    (unsigned long long)c->c2_fallback_timebase,
			    (unsigned long long)c->c2_fallback_context,
			    (unsigned long long)c->c2_fallback_wake_sequence,
			    (unsigned long long)c->c2_fallback_arat);
		}
		puts("]}");
	} else {
		printf("state=%s mode=%s ABI=%u symbols=0x%x dispatch=%u owns=%u pmInitDone=%u CPUs=%u\n",
		    stateName(snapshot.state), modeName(snapshot.mode), snapshot.abi_version, snapshot.symbols_mask,
		    snapshot.pm_dispatch_present, snapshot.owns_dispatch, snapshot.pm_init_done,
		    snapshot.logical_cpu_count);
		printf("C1 requested=%u CPUID mask=0x%x monitor-line=%u..%u C1-substates=%u\n",
		    snapshot.c1_requested, snapshot.c1_boot_capability_mask,
		    snapshot.c1_boot_min_monitor_line, snapshot.c1_boot_max_monitor_line,
		    snapshot.c1_boot_substates);
		printf("C2 requested=%u CPUID mask=0x%x callbacks=0x%x runtime=%u boot-fallback=%u port=0x414 target-residency=36000 ns\n",
		    snapshot.c2_requested, snapshot.c2_boot_capability_mask, snapshot.c2_callback_mask,
		    snapshot.c2_runtime_enabled, snapshot.c2_boot_fallback_reason);
		puts("CPU entries returns HLT MWAIT MWAIT-skip C2 C2-return C2-ns fallback[pending/deadline/timebase/context/sequence/ARAT]");
		for (uint32_t i = 0; i < MPM_MAX_LOGICAL_CPUS; i++) {
			const struct mpm_cpu_counters *c = &snapshot.cpu[i];
			printf("%3u %7llu %7llu %5llu %5llu %13llu %3llu %3llu %9llu %llu/%llu/%llu/%llu/%llu/%llu\n",
			    c->logical_cpu, (unsigned long long)c->entries, (unsigned long long)c->returns,
			    (unsigned long long)c->hlt_entries, (unsigned long long)c->mwait_entries,
			    (unsigned long long)c->mwait_skipped, (unsigned long long)c->c2_entries,
			    (unsigned long long)c->c2_returns, (unsigned long long)c->c2_elapsed_ns,
			    (unsigned long long)c->c2_fallback_pending_interrupt,
			    (unsigned long long)c->c2_fallback_deadline_near,
			    (unsigned long long)c->c2_fallback_timebase,
			    (unsigned long long)c->c2_fallback_context,
			    (unsigned long long)c->c2_fallback_wake_sequence,
			    (unsigned long long)c->c2_fallback_arat);
		}
		printf("invalid_cpu_index=%llu invalid_exit_idle_cpu=%llu\n",
		    (unsigned long long)snapshot.invalid_cpu_index,
		    (unsigned long long)snapshot.invalid_exit_idle_cpu);
	}
	return snapshot.state == MPM_STATE_REGISTERED && snapshot.owns_dispatch && snapshot.pm_init_done == 1 ? 0 : 1;
}

