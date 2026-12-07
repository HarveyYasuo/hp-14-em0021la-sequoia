#ifndef MENDOCINO_IDLE_PROTOCOL_H
#define MENDOCINO_IDLE_PROTOCOL_H

#include <stdint.h>

#define MPM_IDLE_MAGIC 0x4D504931U
#define MPM_IDLE_VERSION 3U
#define MPM_MAX_LOGICAL_CPUS 8U
#define MPM_SELECTOR_STATUS 0U
#define MPM_SELECTOR_CPPC 1U

#define MPM_CPPC_MAGIC 0x43505043U
#define MPM_CPPC_VERSION 2U
#define MPM_CPPC_EPP_MASK 0xFF000000ULL
#define MPM_CPPC_EPP_SHIFT 24U
#define MPM_CPPC_MSR_CAP1 0xC00102B0U
#define MPM_CPPC_MSR_ENABLE 0xC00102B1U
#define MPM_CPPC_MSR_REQUEST 0xC00102B3U
#define MPM_CPPC_MSR_STATUS 0xC00102B4U
#define MPM_CPPC_ROLLBACK_NOT_ATTEMPTED 0xFFFFFFFFU

enum mpm_cppc_operation {
	MPM_CPPC_READ = 0,
	MPM_CPPC_APPLY_PROFILE = 1,
	MPM_CPPC_RESTORE_EPP = 2,
	MPM_CPPC_ROLLBACK = 3,
	MPM_CPPC_INITIALIZE = 4
};

enum mpm_cppc_profile {
	MPM_CPPC_PROFILE_PERFORMANCE = 0,
	MPM_CPPC_PROFILE_BALANCED = 1,
	MPM_CPPC_PROFILE_EFFICIENCY = 2,
	MPM_CPPC_PROFILE_BALANCED_EFFICIENCY = 3,
	MPM_CPPC_PROFILE_CUSTOM = 4
};

enum mpm_cppc_cpu_result {
	MPM_CPPC_CPU_OK = 0,
	MPM_CPPC_CPU_UNSUPPORTED = 1,
	MPM_CPPC_CPU_READ_CAP1_FAILED = 2,
	MPM_CPPC_CPU_READ_ENABLE_FAILED = 3,
	MPM_CPPC_CPU_READ_REQUEST_FAILED = 4,
	MPM_CPPC_CPU_DISABLED = 5,
	MPM_CPPC_CPU_IDENTITY_CHANGED = 6,
	MPM_CPPC_CPU_EXTERNAL_CHANGE = 7,
	MPM_CPPC_CPU_NO_ORIGINAL = 8,
	MPM_CPPC_CPU_WRITE_FAILED = 9,
	MPM_CPPC_CPU_VERIFY_FAILED = 10,
	MPM_CPPC_CPU_ROLLBACK_FAILED = 11
};

enum mpm_cppc_result {
	MPM_CPPC_RESULT_OK = 0,
	MPM_CPPC_RESULT_OPT_IN_MISSING = 1,
	MPM_CPPC_RESULT_SYMBOLS_MISSING = 2,
	MPM_CPPC_RESULT_BUSY = 3,
	MPM_CPPC_RESULT_CPU_COVERAGE = 4,
	MPM_CPPC_RESULT_UNSUPPORTED = 5,
	MPM_CPPC_RESULT_CPPC_DISABLED = 6,
	MPM_CPPC_RESULT_CPU_ERROR = 7,
	MPM_CPPC_RESULT_PARTIAL_ROLLBACK = 8
};

struct mpm_cppc_request {
	uint32_t magic;
	uint32_t version;
	uint32_t size;
	uint32_t operation;
	uint32_t profile;
	uint32_t epp_value; // protocol v2: custom profile only
	uint32_t reserved[2];
};

struct mpm_cppc_cpu {
	uint32_t logical_cpu;
	uint32_t apic_id;
	uint32_t seen;
	uint32_t cpuid_cppc;
	uint32_t result;
	uint32_t status_msr_valid;
	uint32_t original_epp_valid;
	uint32_t last_epp_valid;
	uint32_t original_epp;
	uint32_t last_epp;
	uint32_t rollback_result;
	uint32_t reserved;
	uint64_t cap1;
	uint64_t enable;
	uint64_t request;
	uint64_t status;
};

struct mpm_cppc_snapshot {
	uint32_t magic;
	uint32_t version;
	uint32_t size;
	uint32_t result;
	uint32_t operation;
	uint32_t profile;
	uint32_t expected_cpus;
	uint32_t online_cpus;
	uint32_t seen_mask;
	uint32_t symbols_mask;
	uint32_t write_enabled;
	uint32_t reserved;
	struct mpm_cppc_cpu cpu[MPM_MAX_LOGICAL_CPUS];
};

enum mpm_idle_state {
	MPM_STATE_DISABLED = 0,
	MPM_STATE_PENDING = 1,
	MPM_STATE_SYMBOLS_MISSING = 2,
	MPM_STATE_UNSUPPORTED_CPU = 3,
	MPM_STATE_EXISTING_OWNER = 4,
	MPM_STATE_CALLBACK_MISSING = 5,
	MPM_STATE_REGISTERED = 6,
	MPM_STATE_REGISTRATION_MISMATCH = 7,
	MPM_STATE_LATE_INIT = 8
};

enum mpm_idle_mode {
	MPM_MODE_DISABLED = 0,
	MPM_MODE_HLT = 1,
	MPM_MODE_C1_MWAIT = 2,
	MPM_MODE_HLT_C1_UNSUPPORTED = 3,
	MPM_MODE_HLT_ARGUMENT_CONFLICT = 4,
	MPM_MODE_C2_SYSTEMIO = 5,
	MPM_MODE_C2_C1_FALLBACK = 6
};

enum mpm_c2_boot_fallback_reason {
	MPM_C2_BOOT_NO_ARAT = 1,
	MPM_C2_BOOT_CALLBACKS_MISSING = 2,
	MPM_C2_BOOT_TIMEBASE_SYMBOL_MISSING = 3
};

#define MPM_C1_CAP_MONITOR              (1U << 0)
#define MPM_C1_CAP_LEAF5                (1U << 1)
#define MPM_C1_CAP_SUBSTATE             (1U << 2)
#define MPM_C1_CAP_EXTENSIONS           (1U << 3)
#define MPM_C1_CAP_INTERRUPT_BREAK      (1U << 4)
#define MPM_C1_CAP_MONITOR_LINE         (1U << 5)
#define MPM_C1_CAP_REQUIRED             0x3FU

#define MPM_C2_CAP_LEAF6                (1U << 0)
#define MPM_C2_CAP_ARAT                 (1U << 1)
#define MPM_C2_CAP_REQUIRED             0x03U

#define MPM_C2_CALLBACK_LCPU            (1U << 0)
#define MPM_C2_CALLBACK_INTERRUPT       (1U << 1)
#define MPM_C2_CALLBACK_REQUIRED        0x03U

struct mpm_cpu_counters {
	uint32_t logical_cpu;
	uint32_t c1_capability_mask;
	uint32_t c1_capability_checked;
	uint32_t reserved;
	uint64_t entries;
	uint64_t returns;
	uint64_t hlt_entries;
	uint64_t mwait_entries;
	uint64_t mwait_skipped;
	uint64_t elapsed_tsc_ticks;
	uint64_t hlt_elapsed_tsc_ticks;
	uint64_t mwait_elapsed_tsc_ticks;
	uint32_t c2_capability_mask;
	uint32_t c2_capability_checked;
	uint64_t c2_entries;
	uint64_t c2_returns;
	uint64_t c2_elapsed_ns;
	uint64_t c2_duration_invalid;
	uint64_t c2_fallback_pending_interrupt;
	uint64_t c2_fallback_deadline_near;
	uint64_t c2_fallback_timebase;
	uint64_t c2_fallback_context;
	uint64_t c2_fallback_wake_sequence;
	uint64_t c2_fallback_arat;
};

struct mpm_idle_snapshot {
	uint32_t magic;
	uint32_t version;
	uint32_t size;
	uint32_t state;
	uint32_t mode;
	uint32_t c1_requested;
	uint32_t c1_boot_capability_mask;
	uint32_t c1_boot_min_monitor_line;
	uint32_t c1_boot_max_monitor_line;
	uint32_t c1_boot_substates;
	uint32_t c2_requested;
	uint32_t c2_boot_capability_mask;
	uint32_t c2_callback_mask;
	uint32_t c2_runtime_enabled;
	uint32_t c2_boot_fallback_reason;
	uint32_t symbols_mask;
	uint32_t pm_dispatch_present;
	uint32_t pm_init_done;
	uint32_t owns_dispatch;
	uint32_t logical_cpu_count;
	uint32_t abi_version;
	uint64_t invalid_cpu_index;
	uint64_t invalid_exit_idle_cpu;
	struct mpm_cpu_counters cpu[MPM_MAX_LOGICAL_CPUS];
};

#endif

