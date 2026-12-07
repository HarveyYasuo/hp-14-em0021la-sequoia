#include "../Shared/TelemetryProtocol.h"
#include "../Shared/MendocinoCpu.h"

#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void usage(const char *name) {
	fprintf(stderr, "Usage: %s --cpuid | --sample-once | --all-cpus [--json] [--session-reference] | --interval-ms 100..5000 [--p0-mhz validated-reference]\n", name);
}

static const char *status_name(uint32_t status) {
	switch (status) {
		case MT_STATUS_OK: return "ok";
		case MT_STATUS_UNSUPPORTED_CPU: return "unsupported-cpu";
		case MT_STATUS_NO_MSR_FEATURE: return "cpuid-msr-unavailable";
		case MT_STATUS_NO_CPU_INDEX: return "cpu-index-invalid";
		case MT_STATUS_NO_EFF_FREQ: return "cpuid-eff-freq-unavailable";
		case MT_STATUS_WRONG_CPU: return "request moved to a different CPU; no MSR read";
		case MT_STATUS_MPERF_FAILED: return "safe MPERF read failed";
		case MT_STATUS_APERF_FAILED: return "safe APERF read failed";
		default: return "unknown";
	}
}

static int capture(io_connect_t connection, const struct mt_request *request, struct mt_snapshot *out) {
	size_t output_size = sizeof(*out);
	uint64_t before = mach_absolute_time();
	kern_return_t kr = IOConnectCallStructMethod(connection, MT_SELECTOR_SNAPSHOT,
	    request, sizeof(*request), out, &output_size);
	uint64_t after = mach_absolute_time();
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "IOConnectCallStructMethod failed: 0x%x\n", kr);
		return -1;
	}
	if (output_size != sizeof(*out) || out->magic != MT_TELEMETRY_MAGIC ||
	    out->version != MT_TELEMETRY_VERSION || out->size != sizeof(*out)) {
		fprintf(stderr, "Telemetry protocol mismatch (received %zu bytes)\n", output_size);
		return -1;
	}
	if (out->status != MT_STATUS_OK) {
		fprintf(stderr, "Sample rejected: %s (cpu=%u apic=%u)\n", status_name(out->status),
		    out->cpu.cpu_index, out->cpu.initial_apic_id);
		return -1;
	}
	if (!out->has_msr_feature || !out->eff_freq || out->logical_cpu_count != MT_MAX_LOGICAL_CPUS ||
	    out->cpu.cpu_index >= MT_MAX_LOGICAL_CPUS || out->cpu.initial_apic_id > 255 ||
	    !(out->cpu.flags & MT_CPU_SAFE_PAIRED_READ) || out->cpu.mach_time < before ||
	    out->cpu.mach_time > after) {
		fprintf(stderr, "Invalid sample capability, CPU identity or timestamp\n");
		return -1;
	}
	return 0;
}

static void print_sample(const struct mt_cpu_sample *sample) {
	printf("CPU=%u APIC=%u APERF=%" PRIu64 " MPERF=%" PRIu64 " TSC=%" PRIu64 " Mach=%" PRIu64 "\n",
	    sample->cpu_index, sample->initial_apic_id, sample->aperf, sample->mperf, sample->tsc, sample->mach_time);
}

static int print_delta(const struct mt_snapshot *first, const struct mt_snapshot *last, double p0_mhz) {
	const struct mt_cpu_sample *a = &first->cpu, *b = &last->cpu;
	if (a->cpu_index != b->cpu_index || a->initial_apic_id != b->initial_apic_id ||
	    b->aperf < a->aperf || b->mperf < a->mperf || b->tsc <= a->tsc || b->mach_time <= a->mach_time) {
		fprintf(stderr, "Invalid interval: CPU identity changed or counters are non-monotonic.\n");
		return 1;
	}
	mach_timebase_info_data_t tb = {0};
	if (mach_timebase_info(&tb) != KERN_SUCCESS || !tb.numer || !tb.denom) {
		fprintf(stderr, "Mach timebase unavailable.\n");
		return 1;
	}
	double seconds = (double)(b->mach_time - a->mach_time) * tb.numer / tb.denom / 1e9;
	uint64_t da = b->aperf - a->aperf, dm = b->mperf - a->mperf;
	if (da && !dm) {
		fprintf(stderr, "Invalid interval: APERF advanced while MPERF did not.\n");
		return 1;
	}
	printf("Interval CPU=%u APIC=%u wall=%.6f s dAPERF=%" PRIu64 " dMPERF=%" PRIu64 "\n",
	    a->cpu_index, a->initial_apic_id, seconds, da, dm);
	printf("APERF wall MHz=%.3f | MPERF wall MHz=%.3f | TSC MHz=%.3f (timebase check)\n",
	    da / seconds / 1e6, dm / seconds / 1e6, (b->tsc - a->tsc) / seconds / 1e6);
	if (dm) printf("APERF/MPERF=%.6f\n", (double)da / dm);
	else puts("APERF/MPERF unavailable: zero MPERF delta.");
	if (dm && p0_mhz > 0.0)
		printf("Active MHz=%.3f (operator-supplied P0 %.3f MHz)\n", (double)da / dm * p0_mhz, p0_mhz);
	else
		puts("Active MHz unavailable: requires a valid delta and independently verified P0.");
	return 0;
}

enum {
	kCaptureMs = 3000,
	kSpacingMs = 25,
	kMaxQueries = kCaptureMs / kSpacingMs,
	kMinimumPairMs = 100
};

struct cpu_bucket {
	struct mt_cpu_sample first;
	struct mt_cpu_sample last;
	unsigned samples;
	bool identity_changed;
};

static double mach_ms(uint64_t ticks, mach_timebase_info_data_t tb) {
	return (double)ticks * tb.numer / tb.denom / 1e6;
}

static void collect(struct cpu_bucket *bucket, const struct mt_cpu_sample *sample) {
	if (bucket->identity_changed)
		return;
	if (bucket->samples && sample->initial_apic_id != bucket->first.initial_apic_id) {
		bucket->identity_changed = true;
		return;
	}
	if (!bucket->samples || sample->mach_time <= bucket->last.mach_time ||
	    sample->tsc <= bucket->last.tsc || sample->aperf < bucket->last.aperf ||
	    sample->mperf < bucket->last.mperf) {
		bucket->first = *sample;
		bucket->samples = 0;
	}
	bucket->last = *sample;
	++bucket->samples;
}

static const char *pair_status(const struct cpu_bucket *bucket, double ms) {
	if (bucket->identity_changed) return "identity-changed";
	if (!bucket->samples) return "not-observed";
	if (bucket->samples < 2 || ms < kMinimumPairMs) return "insufficient-span";
	if (bucket->last.aperf != bucket->first.aperf && bucket->last.mperf == bucket->first.mperf)
		return "invalid-counter-delta";
	return "ok";
}

static void print_optional(double value) {
	if (isfinite(value)) printf("%.6f", value);
	else fputs("null", stdout);
}

static int sample_all_cpus(io_connect_t connection, bool json, bool session_reference) {
	const double reference = session_reference ? 2794.748 : NAN;
	const struct mt_request request = {MT_CPU_CURRENT, MT_CPU_CURRENT};
	mach_timebase_info_data_t tb = {0};
	if (mach_timebase_info(&tb) != KERN_SUCCESS || !tb.numer || !tb.denom) {
		fprintf(stderr, "Mach timebase unavailable.\n");
		return 1;
	}
	struct cpu_bucket cpu[MT_MAX_LOGICAL_CPUS] = {0};
	unsigned queries = 0;
	bool interrupted = false;
	uint64_t start = mach_absolute_time();
	while (queries < kMaxQueries && mach_ms(mach_absolute_time() - start, tb) < kCaptureMs) {
		struct mt_snapshot snapshot = {0};
		++queries;
		if (capture(connection, &request, &snapshot) != 0) {
			interrupted = true;
			break;
		}
		collect(&cpu[snapshot.cpu.cpu_index], &snapshot.cpu);
		if (queries == kMaxQueries || mach_ms(mach_absolute_time() - start, tb) >= kCaptureMs)
			break;
		const struct timespec spacing = {0, kSpacingMs * 1000000L};
		if (nanosleep(&spacing, NULL) != 0) {
			perror("nanosleep");
			interrupted = true;
			break;
		}
	}
	const uint64_t finished = mach_absolute_time();
	double elapsed = mach_ms(finished - start, tb) / 1000.0;
	struct timespec wall = {0};
	const bool timestamp_valid = clock_gettime(CLOCK_REALTIME, &wall) == 0 && wall.tv_sec > 0;
	const double captured_at = timestamp_valid ? wall.tv_sec + wall.tv_nsec / 1e9 : NAN;
	bool missing[MT_MAX_LOGICAL_CPUS] = {0};
	unsigned covered = 0;
	if (json) {
		printf("{\"schema\":1,\"elapsed_s\":%.6f,\"queries\":%u,\"interrupted\":%s,\"empirical_reference_mhz\":",
		    elapsed, queries, interrupted ? "true" : "false");
		print_optional(reference);
		fputs(",\"captured_at_unix_s\":", stdout);
		print_optional(captured_at);
		fputs(",\"cpus\":[", stdout);
	} else {
		printf("Opportunistic capture: %u queries in %.3f s%s\n", queries, elapsed,
		    interrupted ? " (interrupted)" : "");
		if (session_reference) printf("Empirical session reference: %.3f MHz\n", reference);
		puts("CPU APIC  samples    wall s   APERF MHz   MPERF MHz     TSC MHz      A/M   est. active %");
	}
	for (unsigned i = 0; i < MT_MAX_LOGICAL_CPUS; ++i) {
		const struct cpu_bucket *b = &cpu[i];
		double ms = b->samples ? mach_ms(b->last.mach_time - b->first.mach_time, tb) : 0;
		const char *status = pair_status(b, ms);
		bool valid = strcmp(status, "ok") == 0;
		missing[i] = !valid;
		covered += valid;
		if (json) {
			printf("%s{\"cpu\":%u,\"apic\":", i ? "," : "", i);
			if (b->samples && !b->identity_changed) printf("%u", b->first.initial_apic_id);
			else fputs("null", stdout);
			printf(",\"samples\":%u,\"status\":\"%s\"", b->samples, status);
		}
		if (!valid) {
			if (json) putchar('}');
			else printf("%3u  %s (%u samples)\n", i, status, b->samples);
			continue;
		}
		uint64_t da = b->last.aperf - b->first.aperf;
		uint64_t dm = b->last.mperf - b->first.mperf;
		uint64_t dt = b->last.tsc - b->first.tsc;
		double ratio = dm ? (double)da / dm : NAN;
		double activity = isfinite(reference) ? 100.0 * (dm / ms / 1000.0) / reference : NAN;
		if (json) {
			printf(",\"interval_s\":%.6f,\"delta_aperf\":%" PRIu64 ",\"delta_mperf\":%" PRIu64
			       ",\"delta_tsc\":%" PRIu64 ",\"effective_mhz\":%.6f,\"mperf_wall_mhz\":%.6f,\"tsc_mhz\":%.6f,\"aperf_mperf_ratio\":",
			    ms / 1000.0, da, dm, dt, da / ms / 1000.0, dm / ms / 1000.0, dt / ms / 1000.0);
			print_optional(ratio);
			fputs(",\"estimated_activity_pct\":", stdout);
			print_optional(activity);
			fputs(",\"sampled_at_unix_s\":", stdout);
			print_optional(captured_at - mach_ms(finished - b->last.mach_time, tb) / 1000.0);
			putchar('}');
		} else {
			printf("%3u %4u %8u %9.3f %11.3f %11.3f %11.3f ", i, b->first.initial_apic_id,
			    b->samples, ms / 1000.0, da / ms / 1000.0, dm / ms / 1000.0, dt / ms / 1000.0);
			if (isfinite(ratio)) printf("%8.4f ", ratio);
			else printf("%8s ", "n/a");
			if (isfinite(activity)) printf("%14.2f\n", activity);
			else printf("%14s\n", "n/a");
		}
	}
	if (json)
		printf("],\"covered\":%u,\"expected\":%u,\"missing\":[", covered, MT_MAX_LOGICAL_CPUS);
	else
		printf("Coverage: %u/%u. Missing:", covered, MT_MAX_LOGICAL_CPUS);
	bool first_missing = true;
	for (unsigned i = 0; i < MT_MAX_LOGICAL_CPUS; ++i) {
		if (missing[i]) {
			printf("%s%u", json ? (first_missing ? "" : ",") : " ", i);
			first_missing = false;
		}
	}
	puts(json ? "]}" : (first_missing ? " none" : ""));
	return covered == MT_MAX_LOGICAL_CPUS && !interrupted ? 0 : 1;
}

int main(int argc, char **argv) {
	if (argc == 2 && !strcmp(argv[1], "--cpuid")) {
		const struct mt_cpu_features f = mt_detect_cpu();
		printf("CPUID: AMD=%u family=%02x model=%02x stepping=%x MSR=%u EffFreq=%u invariant-TSC=%u logical-id-capacity=%u leaf6.ecx=0x%08x\n",
		    f.amd, f.family, f.model, f.stepping, f.msr, f.eff_freq, f.invariant_tsc,
		    f.logical_id_capacity, f.leaf6_ecx);
		return f.amd && f.family == 0x17 && f.model == 0xA0 && f.msr && f.eff_freq &&
		    f.logical_id_capacity == MT_MAX_LOGICAL_CPUS ? 0 : 1;
	}

	const bool all_cpus = argc > 1 && !strcmp(argv[1], "--all-cpus");
	bool json = false, session_reference = false;
	unsigned long interval_ms = 0;
	double p0_mhz = 0.0;
	if (all_cpus) {
		for (int i = 2; i < argc; ++i) {
			if (!json && !strcmp(argv[i], "--json")) json = true;
			else if (!session_reference && !strcmp(argv[i], "--session-reference")) session_reference = true;
			else {
				usage(argv[0]);
				return 2;
			}
		}
	} else if (!(argc == 2 && !strcmp(argv[1], "--sample-once"))) {
		char *end;
		if ((argc != 3 && argc != 5) || strcmp(argv[1], "--interval-ms")) {
			usage(argv[0]);
			return 2;
		}
		interval_ms = strtoul(argv[2], &end, 10);
		if (*end || interval_ms < 100 || interval_ms > 5000) {
			usage(argv[0]);
			return 2;
		}
		if (argc == 5) {
			p0_mhz = strtod(argv[4], &end);
			if (strcmp(argv[3], "--p0-mhz") || *end || !isfinite(p0_mhz) ||
			    p0_mhz <= 0.0 || p0_mhz > 10000.0) {
				usage(argv[0]);
				return 2;
			}
		}
	}
	if (geteuid() != 0) {
		fprintf(stderr, "Run as root: the kext user client is administrator-only.\n");
		return 1;
	}
	io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault,
	    IOServiceMatching("MendocinoTelemetry"));
	if (!service) {
		fprintf(stderr, "MendocinoTelemetry service is not registered.\n");
		return 1;
	}
	io_connect_t connection = MACH_PORT_NULL;
	kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
	IOObjectRelease(service);
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "IOServiceOpen failed: 0x%x\n", kr);
		return 1;
	}

	if (all_cpus) {
		int status = sample_all_cpus(connection, json, session_reference);
		IOServiceClose(connection);
		return status;
	}

	struct mt_snapshot first = {0}, last = {0};
	struct mt_request request = {MT_CPU_CURRENT, MT_CPU_CURRENT};
	int status = 1;
	if (capture(connection, &request, &first) == 0) {
		print_sample(&first.cpu);
		status = 0;
		if (interval_ms) {
			const struct timespec delay = {(time_t)(interval_ms / 1000), (long)(interval_ms % 1000) * 1000000L};
			request.expected_cpu = first.cpu.cpu_index;
			request.expected_apic = first.cpu.initial_apic_id;
			status = 1;
			if (nanosleep(&delay, NULL) != 0)
				perror("nanosleep");
			else if (capture(connection, &request, &last) == 0) {
				print_sample(&last.cpu);
				status = print_delta(&first, &last, p0_mhz);
			}
		}
	}
	IOServiceClose(connection);
	return status;
}
