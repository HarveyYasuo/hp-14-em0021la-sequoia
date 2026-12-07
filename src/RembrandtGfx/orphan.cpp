//
//  cfg-v49-UMA-LOCK-TELEMETRY: v48 with corrected lock_busy wait telemetry.
//
//  v48 (and v44-v47) reset the per-pass wait counters and read them inside the critical section,
//  before orgUnlockBusy. A waiter blocked by the pass can only increment after that unlock, so the
//  counters always read 0 and the next pass reset the evidence. v49 replaces them with cumulative,
//  atomic counters: the waiter increments after acquiring the lock (i.e. after the pass released
//  it), and at the start of the next pass the delta since the previous snapshot is attributed to
//  the previous pass. That delta is logged only after the pass unlocks. gWindowMaxNs is
//  read-and-cleared at the snapshot; count, sum and gTotalMaxNs are monotonic for the whole boot.
//
//  The collector is unchanged: same trigger, budget sync, entry control, gap, guards and prune.
//  The only new work is on the measured path (a waiter during a pass) and the extra log line after
//  unlock; the uncontended fast path is still a single load and branch.
//
//  cfg-v48-UMA-ENTRY-CONTROL: v47 plus an independent trigger by reusable entry count
//  (kEntryLimit = 256) and a forced deterministic pass when it fires below the byte threshold.
//
//  v47 authorized a pass only by `pool bytes > gSoftBytes`. With ~4 KiB entries the pool can hold
//  thousands of entries while staying below that byte threshold; the v46 boot showed passes with
//  3,000-4,000 entries. v48 adds `pool entries >= 256` as an independent authorization.
//
//  When the entry trigger fires with bytes <= gSoftBytes, writing budget = gSoftBytes would not
//  satisfy the native strict compare (`bytes > budget`) and the prune could no-op. For that pass
//  only the budget is set to `bytes - 1` (only when bytes > 0), which guarantees `bytes > budget`,
//  and it is restored to gSoftBytes immediately after the prune, still under lock_busy.
//  Byte-triggered passes keep the v47 budget = gSoftBytes.
//
//  The 100 ms minimum gap is kept. It limits how often a trigger can run, but a burst can add
//  thousands of entries inside that window; the entry trigger is not a hard cap and the native
//  prune remains indivisible. Bypassing the gap was rejected: the native prune can leave entries,
//  so an entry-only trigger on every unlock could hammer lock_busy.
//
//  Everything else (trigger point, adaptive byte threshold, gap/backoff, guards, measurements,
//  dealloc/free/rejects) is unchanged from v47.
//
//  cfg-v47-UMA-BUDGET-SYNC: v47 keeps the native pool budget synchronized to the current adaptive
//  trigger threshold instead of a fixed 4 MiB.
//
//  v46 fixed the budget at 4 MiB. That was enough while the adaptive threshold was 8 or 4 MiB, but
//  after a slow pass halved the threshold to 2 MiB (or 1 MiB) the trigger could fire with
//  2 MiB < pool <= 4 MiB. The native prune only takes its all-or-nothing branch when
//  `pool+0x50 > pool+0x48` (strict unsigned compare); below 4 MiB it fell into the secondary age
//  gate and produced no-op passes again.
//
//  v47 writes `pool+0x48 = gSoftBytes` (the live adaptive threshold) at every point where the
//  budget is established: on the first unlock, immediately before each prune, and immediately
//  after a slow pass halves the threshold. Because the trigger is strict (`pool > gSoftBytes`) and
//  the native compare is strict (`pool > budget`), budget == gSoftBytes guarantees that any pass we
//  start takes the deterministic branch. The budget never remains above the trigger threshold.
//
//  Everything else (trigger point, adaptive threshold, gap, guards and measurements) is unchanged
//  from v46/v44.
//
//  Why the budget matters: IOAccelOrphanedMemoryPool::pruneReusableOrphanedMemory (0x14e657d6)
//  compares pool+0x50 (reusable bytes) with pool+0x48 (budget). When bytes > budget it walks the
//  whole reusable list and prunes every entry; otherwise it falls into a secondary age gate
//  (pool+0x10 + node+0x2c vs accel+0xbc) that can no-op.
//
//  v44-UMA-ADAPTIVE-RECLAIM: adaptive reclaim of the reusable orphaned VRAM pool
//  (IOAccelOrphanedVidMemoryPool, accel+0xbc8) driven from the accelerator's own lock_busy.
//
//  v43 wrote a 64 MiB budget on accel+0xbc8 and called the native prune from the native
//  collector. Two things were learnt from the physical log (~/Desktop/rmb-v43.log):
//
//  1. The collector is kicked with a 0xea60 (60 s) timer and only prunes the system pool
//     (accel+0xb60). The VRAM pool therefore grew to 142-210 MiB before each drain, i.e. the
//     "budget" was only a trigger for an all-or-nothing pass, not a cap.
//  2. IOAccelOrphanedMemoryPool::pruneReusableOrphanedMemory (0x14e657d6) takes no count or time
//     argument: when pool+0x50 > pool+0x48 it walks the whole reusable list and calls
//     IOAccelMemory::pruneOrphanedMappings on every entry. Dumping everything costs 11-27 ms,
//     which is added to lock_busy and can delay a WindowServer submit.
//
//  There is no native "prune at most N bytes/entries" entry point, so the work is not capped
//  inside the function. What *can* be bounded is the input: if the pool is kept small, the same
//  native pass is short. This file therefore drops v43's mass drain and calls the very same
//  native prune, from the tail of an existing lock_busy critical section, only when the pool
//  crosses a small threshold and after a minimum gap. No new lock is taken, no lock is released,
//  and the prune function is never interrupted: it is called exactly as Apple's collector calls
//  it, just more often and with a small pool.
//
//  Trigger point: IOGraphicsAccelerator2::unlock_busy. Every holder of lock_busy calls it, so it
//  is frequent during allocation churn, and the caller owns the lock: the pool list is protected
//  exactly as in reusable_orphaned_memory_pool_collector (which also prunes under lock_busy).
//  The same gate the collector uses is honoured: only prune when accel+0xc78 bit 1 is set and
//  bit 4 (no more collecting / teardown) is clear.
//
//  Measurements per pass: pool bytes/entries before and after, free/fixed-free immediately before
//  and after, AMDAccelVidMemory::deallocPhysical call delta (real physical frees), allocateLargeBlocks
//  rejects, pass duration, and the effective lock_busy wait of every client (WindowServer included)
//  while the pass holds the lock.
//
//  -rmbnoorphan disables the whole path.
//

#include "rmb.hpp"
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <string.h>

namespace {

// IOGraphicsAccelerator2 embedded orphan pools and fields (see the v43 notes).
constexpr uint64_t kPoolOffset = 0xbc8;  // IOAccelOrphanedVidMemoryPool inside the accelerator
constexpr uint64_t kPoolAccel = 0x08;    // back pointer to the accelerator
constexpr uint64_t kPoolBytes = 0x50;    // reusable bytes
constexpr uint64_t kPoolCount = 0x40;    // reusable entries
constexpr uint64_t kPoolBudget = 0x48;   // native all-or-nothing budget
constexpr uint64_t kAccelFlags = 0xc78;  // 0x2 = collector allowed, 0x10 = teardown

constexpr uint32_t kFlagReady = 0x2;
constexpr uint32_t kFlagNoCollect = 0x10;

// v47: the native budget is not a constant. It mirrors gSoftBytes (the live adaptive trigger
// threshold) so that a strict trigger (`pool > gSoftBytes`) always satisfies the native strict
// compare (`pool > budget`). It is written on the first unlock, before every prune, and after a
// slow pass halves the threshold.

// Thresholds. kSoftBytes is the amount of orphaned VRAM we allow to accumulate; it only shrinks
// (never grows) when a pass is measured as slow, so the worst case converges downwards.
constexpr uint64_t kSoftBytes = 8ULL << 20;
constexpr uint64_t kMinSoftBytes = 1ULL << 20;
// v48: independent entry-count trigger. At the observed 3.6-8.4 us per entry, 256 entries cost
// roughly 1-2 ms, below the 4 ms slow threshold. This is the initial value, not a hard cap.
constexpr uint32_t kEntryLimit = 256;
constexpr uint64_t kAlarmBytes = 64ULL << 20;  // v43's old budget, now only an alarm
constexpr uint64_t kGapNs = 100ULL * 1000 * 1000;       // 100 ms between passes
constexpr uint64_t kMaxGapNs = 1000ULL * 1000 * 1000;   // backoff ceiling when nothing moved
constexpr uint64_t kSlowNs = 4ULL * 1000 * 1000;        // objective: 2-4 ms per intervention

// AMDHWMemory allocators and allocateLargeBlocks counters (same as v43).
constexpr uint64_t kHWMemAlloc = 0x68, kHWMemAllocFixed = 0x70;
constexpr uint64_t kAllocTotal = 0x100, kAllocSuccess = 0x108;
constexpr uint64_t kAllocatorFree = 0x50;

// Prologues checked before routing the two tiny, very hot lock functions. Lilu copies whole
// instructions up to the jump size; these prefixes have no relative branch, so the trampoline is
// position independent. If the bytes differ the hook is skipped instead of risking a bad patch.
const uint8_t kLockBusyProlog[] = {0x55, 0x48, 0x89, 0xe5, 0x48, 0x81, 0xc7, 0x58, 0x01, 0x00, 0x00};
const uint8_t kUnlockBusyProlog[] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xfb,
                                     0x48, 0x81, 0xc7, 0x58, 0x01, 0x00, 0x00};

using VoidFn = void (*)(uint64_t);

mach_vm_address_t orgLockBusy, orgUnlockBusy, orgAccelFree, orgDeallocPhys;
uint64_t gPrune;
uint64_t gHWMem;
uint64_t gLastRejects;
uint64_t gNextPassNs;
uint64_t gGapNs = kGapNs;
uint64_t gSoftBytes = kSoftBytes;

uint32_t gPasses, gSlowPasses, gZeroPasses, gOvershoots;
// v49: cumulative wait telemetry. A waiter blocked by our prune can only increment after
// orgUnlockBusy releases the lock, so these counters are never reset per pass. The delta since the
// previous snapshot is settled at the start of the next pass and logged after that pass unlocks.
uint64_t gWaitCount, gWaitSumNs, gWindowMaxNs, gTotalMaxNs;
uint64_t gSnapWaitCount, gSnapWaitSumNs;
uint64_t gDeallocCalls;

volatile bool gMeasuring;
volatile bool gInPass;
volatile bool gEnabled = true;
volatile bool gBudgetSet;

inline uint64_t rd64(uint64_t base, uint64_t off) {
	return *reinterpret_cast<volatile uint64_t *>(base + off);
}
inline uint32_t rd32(uint64_t base, uint64_t off) {
	return *reinterpret_cast<volatile uint32_t *>(base + off);
}

inline uint64_t nowNs() {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

// v49: atomic max without a lock. Used only on the measured path (a waiter blocked by a pass), so
// the uncontended fast path remains a single load and branch.
inline void waitMaxUpdate(uint64_t *slot, uint64_t v) {
	uint64_t cur = __atomic_load_n(slot, __ATOMIC_RELAXED);
	while (v > cur &&
	       !__atomic_compare_exchange_n(slot, &cur, v, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
	}
}

uint64_t allocatorFree(uint64_t hwmem, uint64_t slot) {
	auto alloc = hwmem ? rd64(hwmem, slot) : 0;
	return alloc ? rd64(alloc, kAllocatorFree) : 0;
}

uint64_t allocRejects(uint64_t hwmem) {
	if (!hwmem)
		return 0;
	uint64_t total = rd64(hwmem, kAllocTotal), ok = rd64(hwmem, kAllocSuccess);
	return total >= ok ? total - ok : 0;
}

bool prologMatches(mach_vm_address_t fn, const uint8_t *want, size_t n) {
	return fn && memcmp(reinterpret_cast<const void *>(fn), want, n) == 0;
}

// A small (5-byte) jump is used only when the target is within int32 range. That keeps the
// trampoline copy of lock_busy (11 bytes) clear of its relative `jmp IOLockLock`.
bool withinSmallJump(mach_vm_address_t from, mach_vm_address_t to) {
	int64_t d = static_cast<int64_t>(to) - static_cast<int64_t>(from);
	return d > -(1LL << 31) && d < (1LL << 31) - 0x1000;
}

// Metrics of one intervention. They are captured while lock_busy is held and printed only after
// the lock is released: kernel printf formats into the msgbuf under its own lock, so logging from
// inside the critical section would lengthen it for no reason. v49: wait metrics are settled at the
// start of this pass (they belong to the previous pass) and are still printed only after unlock.
struct PassStats {
	uint32_t index, count, afterCount;
	uint32_t prevPass, prevWaits;
	uint64_t bytes, after, free0, free1, fixed0, fixed1, rej0, rej1, dealloc0, dealloc1;
	uint64_t prevWaitMaxNs, prevWaitSumNs;
	uint64_t totalWaits, totalWaitMaxNs, totalWaitSumNs;
	uint64_t durNs, soft, gapMs;
	bool slow, overshoot, entryForced;
};

void doPass(uint64_t accel, PassStats &s) {
	uint64_t pool = accel + kPoolOffset;
	s.bytes = rd64(pool, kPoolBytes);
	s.count = rd32(pool, kPoolCount);
	s.free0 = allocatorFree(gHWMem, kHWMemAlloc);
	s.fixed0 = allocatorFree(gHWMem, kHWMemAllocFixed);
	s.rej0 = allocRejects(gHWMem);
	s.dealloc0 = gDeallocCalls;

	gPasses++;
	s.index = gPasses;
	// v49: settle the waits completed after the previous pass released lock_busy. The counters are
	// cumulative and never reset per pass; the delta since the last snapshot belongs to the previous
	// pass. By the time this pass holds the lock, every waiter queued ahead of it has acquired and
	// incremented, so the delta is complete. gWindowMaxNs is read-and-cleared atomically.
	uint64_t wc = __atomic_load_n(&gWaitCount, __ATOMIC_RELAXED);
	uint64_t ws = __atomic_load_n(&gWaitSumNs, __ATOMIC_RELAXED);
	s.prevPass = s.index > 1 ? s.index - 1 : 0;
	s.prevWaits = static_cast<uint32_t>(wc - gSnapWaitCount);
	s.prevWaitSumNs = ws - gSnapWaitSumNs;
	s.prevWaitMaxNs = __atomic_exchange_n(&gWindowMaxNs, 0, __ATOMIC_RELAXED);
	s.totalWaits = wc;
	s.totalWaitSumNs = ws;
	s.totalWaitMaxNs = __atomic_load_n(&gTotalMaxNs, __ATOMIC_RELAXED);
	gSnapWaitCount = wc;
	gSnapWaitSumNs = ws;

	uint64_t t0 = nowNs();
	// v48: a byte-triggered pass keeps the v47 budget (gSoftBytes). An entry-only pass can have
	// bytes <= gSoftBytes, so writing that value would not satisfy the native `pool > budget`
	// compare. For that pass only, lower the budget to bytes-1 (bytes > 0 is guaranteed by the
	// trigger) to force the deterministic branch; the post-pass write below restores gSoftBytes
	// before the caller's lock_busy is released.
	bool byteTrigger = s.bytes > gSoftBytes;
	s.entryForced = !byteTrigger && s.count >= kEntryLimit && s.bytes > 0;
	uint64_t passBudget = s.entryForced ? s.bytes - 1 : gSoftBytes;
	*reinterpret_cast<volatile uint64_t *>(pool + kPoolBudget) = passBudget;
	gMeasuring = true;
	reinterpret_cast<VoidFn>(gPrune)(pool);  // the same native pass Apple's collector runs
	gMeasuring = false;
	uint64_t t1 = nowNs();

	s.after = rd64(pool, kPoolBytes);
	s.afterCount = rd32(pool, kPoolCount);
	s.free1 = allocatorFree(gHWMem, kHWMemAlloc);
	s.fixed1 = allocatorFree(gHWMem, kHWMemAllocFixed);
	s.rej1 = allocRejects(gHWMem);
	s.dealloc1 = gDeallocCalls;
	s.durNs = t1 > t0 ? t1 - t0 : 0;

	uint64_t recovered = s.bytes > s.after ? s.bytes - s.after : 0;
	s.slow = s.durNs > kSlowNs;
	s.overshoot = s.bytes > kAlarmBytes;
	if (s.slow) {
		gSlowPasses++;
		if (gSoftBytes > kMinSoftBytes)
			gSoftBytes /= 2;  // converge to a threshold whose pass fits the objective
	} else if (!recovered) {
		gZeroPasses++;
	}
	if (s.overshoot)
		gOvershoots++;
	// v48: restore/sync the persistent budget after the prune. This undoes the temporary bytes-1
	// value of an entry-forced pass and publishes the new threshold after a slow pass, all before
	// the caller's lock_busy is released.
	*reinterpret_cast<volatile uint64_t *>(pool + kPoolBudget) = gSoftBytes;

	if (!recovered)
		gGapNs = gGapNs * 2 > kMaxGapNs ? kMaxGapNs : gGapNs * 2;
	else
		gGapNs = kGapNs;
	gNextPassNs = t1 + gGapNs;

	s.soft = gSoftBytes;
	s.gapMs = gGapNs / 1000000;
}

void logPass(const PassStats &s) {
	uint64_t recovered = s.bytes > s.after ? s.bytes - s.after : 0;
	uint32_t recoveredN = s.count > s.afterCount ? s.count - s.afterCount : 0;
	LOG("orphan: pass %u pool %llu B/%u -> %llu B/%u, moved %llu B/%u in %llu us%s%s%s; "
	    "soft %llu B, gap %llu ms",
	    s.index, s.bytes, s.count, s.after, s.afterCount, recovered, recoveredN, s.durNs / 1000,
	    s.slow ? " SLOW" : "", s.overshoot ? " OVERSHOOT" : "",
	    s.entryForced ? " BY-ENTRIES" : "", s.soft, s.gapMs);
	// deallocPhysical is a call count, not bytes: one call frees one physical allocation. The byte
	// accounting of the pass is `moved` and the free/fixed-free delta.
	LOG("orphan: pass %u free %llu -> %llu B, fixed-free %llu -> %llu B; dealloc calls +%llu "
	    "(total %llu); rejects %llu (+%llu)",
	    s.index, s.free0, s.free1, s.fixed0, s.fixed1,
	    s.dealloc1 >= s.dealloc0 ? s.dealloc1 - s.dealloc0 : 0, s.dealloc1, s.rej1,
	    s.rej1 >= s.rej0 ? s.rej1 - s.rej0 : 0);
	// v49: waits are logged only after this pass released lock_busy. The delta belongs to the
	// previous pass, whose waiters could only increment after its unlock; the totals are cumulative
	// and monotonic across the whole boot.
	if (s.prevPass)
		LOG("orphan: pass %u lock waits: pass %u settled after release with %u waiters, "
		    "max %llu us, sum %llu us; cumulative %llu waiters, max %llu us, sum %llu us",
		    s.index, s.prevPass, s.prevWaits, s.prevWaitMaxNs / 1000, s.prevWaitSumNs / 1000,
		    s.totalWaits, s.totalWaitMaxNs / 1000, s.totalWaitSumNs / 1000);
}

void wrapUnlockBusy(uint64_t self) {
	PassStats s;
	bool collected = false;
	if (gEnabled && gPrune && !gInPass) {
		if (!gBudgetSet) {
			// v47: the pool budget is per accelerator instance and tracks the live adaptive
			// threshold. Write it once as soon as the instance is available; the strict trigger
			// below (`pool > gSoftBytes`) and the strict native compare (`pool > budget`) then
			// agree. 0x48 is the 64-bit budget compared against pool+0x50.
			*reinterpret_cast<volatile uint64_t *>(self + kPoolOffset + kPoolBudget) = gSoftBytes;
			gBudgetSet = true;
			LOG("orphan: native pool budget synced to adaptive threshold %llu B", gSoftBytes);
		}
		uint32_t flags = rd32(self, kAccelFlags);
		if ((flags & kFlagReady) && !(flags & kFlagNoCollect)) {
			uint64_t bytes = rd64(self + kPoolOffset, kPoolBytes);
			uint32_t count = rd32(self + kPoolOffset, kPoolCount);
			// v48: independent entry-count authorization. It still honours the v47 gap: a burst
			// can exceed 256 entries inside the 100 ms window, so this is not a hard cap, but it
			// lets the next allowed unlock prune on entries alone even with bytes <= gSoftBytes.
			bool byteTrigger = bytes > gSoftBytes;
			bool entryTrigger = count >= kEntryLimit && bytes > 0;
			if ((byteTrigger || entryTrigger) && nowNs() >= gNextPassNs) {
				gInPass = true;
				doPass(self, s);
				gInPass = false;
				collected = true;
			}
		}
	}
	reinterpret_cast<VoidFn>(orgUnlockBusy)(self);
	if (collected)
		logPass(s);
}

// Every client of lock_busy (IOAccelContext2::submit_data_buffers, IOAccelCommandQueue,
// IOAccelSharedUserClient::new_resource, ...) lands here. While a pass holds the lock we record
// how long the acquisition actually took, which is the effective wait of WindowServer et al.
// v49: the counters are cumulative and this increment happens after the wait completes, i.e. after
// the pass released the lock; the next pass settles the delta.
void wrapLockBusy(uint64_t self) {
	if (!gMeasuring) {
		reinterpret_cast<VoidFn>(orgLockBusy)(self);
		return;
	}
	uint64_t t0 = nowNs();
	reinterpret_cast<VoidFn>(orgLockBusy)(self);
	uint64_t d = nowNs() - t0;
	__atomic_add_fetch(&gWaitCount, 1, __ATOMIC_RELAXED);
	__atomic_add_fetch(&gWaitSumNs, d, __ATOMIC_RELAXED);
	waitMaxUpdate(&gWindowMaxNs, d);
	waitMaxUpdate(&gTotalMaxNs, d);
}

// Count of physical-free executions. This is *not* bytes: one call releases one allocation, and the
// bytes actually returned are read from free/fixed-free, never inferred from this counter.
void wrapDeallocPhysical(uint64_t self) {
	__atomic_add_fetch(&gDeallocCalls, 1, __ATOMIC_RELAXED);
	reinterpret_cast<VoidFn>(orgDeallocPhys)(self);
}

void wrapAccelFree(uint64_t self) {
	gEnabled = false;
	LOG("orphan: accelerator freeing, adaptive reclaim stops after %u passes", gPasses);
	reinterpret_cast<VoidFn>(orgAccelFree)(self);
}

}  // namespace

void orphanSetHWMem(uint64_t hwmem) {
	gHWMem = hwmem;
}

// AMDRadeonX6000 side: count real physical frees. Called from probeRouteAccel, which already has
// the accelerator kext index and range.
void orphanRouteAccel(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (checkKernelArgument("-rmbnoorphan"))
		return;
	KernelPatcher::RouteRequest req {
		"__ZN32AMDRadeonX6000_AMDAccelVidMemory15deallocPhysicalEv",
		wrapDeallocPhysical, orgDeallocPhys,
	};
	if (patcher.routeMultiple(index, &req, 1, address, size))
		LOG("orphan: deallocPhysical counter routed");
	else
		LOG("orphan: deallocPhysical route FAILED (err %d)", patcher.getError());
	patcher.clearError();
}

// IOAcceleratorFamily2 side: the adaptive trigger and the measurements.
void orphanRoute(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (checkKernelArgument("-rmbnoorphan")) {
		gEnabled = false;
		LOG("orphan: disabled (-rmbnoorphan), no adaptive reclaim");
		return;
	}

	gPrune = patcher.solveSymbol(index,
	    "__ZN25IOAccelOrphanedMemoryPool27pruneReusableOrphanedMemoryEv", address, size);
	patcher.clearError();
	if (!gPrune) {
		gEnabled = false;
		LOG("orphan: pruneReusableOrphanedMemory not found, adaptive reclaim disabled");
		return;
	}

	auto unlockFn = patcher.solveSymbol(index, "__ZN22IOGraphicsAccelerator211unlock_busyEv", address, size);
	patcher.clearError();
	if (!prologMatches(unlockFn, kUnlockBusyProlog, sizeof(kUnlockBusyProlog))) {
		gEnabled = false;
		LOG("orphan: unlock_busy prologue differs (%llx), adaptive reclaim not installed", unlockFn);
		return;
	}

	KernelPatcher::RouteRequest ur {
		"__ZN22IOGraphicsAccelerator211unlock_busyEv", wrapUnlockBusy, orgUnlockBusy,
	};
	if (patcher.routeMultiple(index, &ur, 1, address, size))
		LOG("orphan: adaptive reclaim on unlock_busy (threshold %llu B)", gSoftBytes);
	else {
		gEnabled = false;
		LOG("orphan: unlock_busy route FAILED (err %d), adaptive reclaim disabled", patcher.getError());
	}
	patcher.clearError();

	auto lockFn = patcher.solveSymbol(index, "__ZN22IOGraphicsAccelerator29lock_busyEv", address, size);
	patcher.clearError();
	if (prologMatches(lockFn, kLockBusyProlog, sizeof(kLockBusyProlog)) &&
	    withinSmallJump(lockFn, reinterpret_cast<mach_vm_address_t>(wrapLockBusy))) {
		KernelPatcher::RouteRequest lr {
			"__ZN22IOGraphicsAccelerator29lock_busyEv", wrapLockBusy, orgLockBusy,
		};
		if (patcher.routeMultiple(index, &lr, 1, address, size))
			LOG("orphan: lock_busy wait meter routed");
		else
			LOG("orphan: lock_busy meter FAILED (err %d)", patcher.getError());
		patcher.clearError();
	} else {
		LOG("orphan: lock_busy not routed, wait measurement omitted");
	}

	auto freeFn = patcher.solveSymbol(index, "__ZN22IOGraphicsAccelerator24freeEv", address, size);
	patcher.clearError();
	if (freeFn) {
		KernelPatcher::RouteRequest fr {
			"__ZN22IOGraphicsAccelerator24freeEv", wrapAccelFree, orgAccelFree,
		};
		if (patcher.routeMultiple(index, &fr, 1, address, size))
			LOG("orphan: accelerator free guard routed");
		else
			LOG("orphan: free guard FAILED (err %d)", patcher.getError());
		patcher.clearError();
	}
}
