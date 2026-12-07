#ifndef MENDOCINO_TELEMETRY_PROTOCOL_H
#define MENDOCINO_TELEMETRY_PROTOCOL_H

#include <stdint.h>

#define MT_TELEMETRY_MAGIC 0x4D544C31U
#define MT_TELEMETRY_VERSION 3U
#define MT_MAX_LOGICAL_CPUS 8U
#define MT_SELECTOR_SNAPSHOT 0U

enum mt_status {
	MT_STATUS_OK = 0,
	MT_STATUS_UNSUPPORTED_CPU = 1,
	MT_STATUS_NO_MSR_FEATURE = 2,
	MT_STATUS_SAFE_PROBE_FAILED = 3,
	MT_STATUS_NO_CPU_INDEX = 4,
	MT_STATUS_NOT_PROBED = 5,
	MT_STATUS_NO_EFF_FREQ = 6,
	MT_STATUS_WRONG_CPU = 7,
	MT_STATUS_MPERF_FAILED = 8,
	MT_STATUS_APERF_FAILED = 9
};

enum mt_cpu_flags {
	MT_CPU_SAFE_PROBE_PASSED = 1U << 0,
	MT_CPU_SAFE_PAIRED_READ = 1U << 1
};

struct mt_cpu_sample {
	uint32_t cpu_index;
	uint32_t status;
	uint32_t flags;
	uint32_t initial_apic_id;
	uint64_t aperf;
	uint64_t mperf;
	uint64_t tsc;
	uint64_t mach_time;
};

#define MT_CPU_CURRENT UINT32_MAX

struct mt_request {
	uint32_t expected_cpu;
	uint32_t expected_apic;
};

struct mt_snapshot {
	uint32_t magic;
	uint32_t version;
	uint32_t size;
	uint32_t status;
	uint32_t family;
	uint32_t model;
	uint32_t stepping;
	uint32_t logical_cpu_count;
	uint32_t has_msr_feature;
	uint32_t invariant_tsc;
	uint32_t eff_freq;
	uint32_t leaf6_ecx;
	struct mt_cpu_sample cpu;
};

#endif
