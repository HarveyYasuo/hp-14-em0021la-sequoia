#ifndef MENDOCINO_CPU_H
#define MENDOCINO_CPU_H

#include <stdint.h>

struct mt_cpuid {
	uint32_t a, b, c, d;
};

static inline struct mt_cpuid mt_cpuid_read(uint32_t leaf, uint32_t subleaf) {
	struct mt_cpuid r;
	__asm__ volatile("cpuid" : "=a"(r.a), "=b"(r.b), "=c"(r.c), "=d"(r.d)
	                       : "a"(leaf), "c"(subleaf));
	return r;
}

struct mt_cpu_features {
	uint32_t family, model, stepping;
	uint32_t logical_id_capacity, initial_apic_id;
	uint32_t amd, msr, eff_freq, invariant_tsc;
	uint32_t leaf6_ecx;
};

static inline struct mt_cpu_features mt_detect_cpu(void) {
	const struct mt_cpuid root = mt_cpuid_read(0, 0);
	const struct mt_cpuid id = mt_cpuid_read(1, 0);
	struct mt_cpu_features f;
	const uint32_t base_family = (id.a >> 8) & 15U;
	f.amd = root.b == 0x68747541 && root.d == 0x69746e65 && root.c == 0x444d4163;
	f.family = base_family + (base_family == 15U ? ((id.a >> 20) & 255U) : 0U);
	f.model = ((id.a >> 4) & 15U) | ((base_family == 15U || base_family == 6U) ?
	                                ((id.a >> 12) & 0xf0U) : 0U);
	f.stepping = id.a & 15U;
	f.logical_id_capacity = (id.b >> 16) & 255U;
	f.initial_apic_id = id.b >> 24;
	f.msr = (id.d >> 5) & 1U;
	f.leaf6_ecx = root.a >= 6U ? mt_cpuid_read(6, 0).c : 0U;
	f.eff_freq = f.leaf6_ecx & 1U;
	f.invariant_tsc = mt_cpuid_read(0x80000000, 0).a >= 0x80000007U &&
	                  (mt_cpuid_read(0x80000007, 0).d & (1U << 8)) != 0U;
	return f;
}

#endif
