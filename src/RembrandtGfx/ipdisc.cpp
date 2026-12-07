//
//  ipdisc.cpp: 610M port, milestone M1. Probe of the Radeon 610M "Mendocino" (1002:1506).
//
//  When the GPU's PCI nub is published: log its ID, revision, COMMAND and BARs and, only if memory
//  decode is already on, read the IP discovery table through MM_INDEX/MM_DATA and print one
//  "probe: ip" line per IP, to diff against Linux's ip_discovery sysfs tree.
//
//  HARDWARE WRITES: exactly two registers, MM_INDEX (dword 0) and MM_INDEX_HI (dword 6), in mmCopy()
//  below and nowhere else. Both are read first and written back afterwards. Config space is only
//  read; every other mapping here is kIOMapReadOnly; the table is parsed from a copy with every offset
//  checked first. On any mismatch: log what was found and return. -rmbprobero skips mmCopy (no write
//  at all: identity, BARs, the two size registers and the cross-check only).
//
//  FACT (Linux v6.12, drivers/gpu/drm/amd/):
//   - the register BAR is PCI BAR 5 (amdgpu/amdgpu_device.c:4157-4158);
//   - mmRCC_CONFIG_MEMSIZE (dword 0xde3) is the VRAM size in MB; the discovery binary is the 10 KB at
//     VRAM offset size - 64 KB (amdgpu/amdgpu_discovery.c:118,285-290, amdgpu_discovery.h:27-28);
//   - at init Linux reads it with MM_INDEX = (u32)pos | 0x80000000, MM_INDEX_HI = pos >> 31, value in
//     MM_DATA, dwords 0x0 / 0x6 / 0x1 (amdgpu/amdgpu_device.c:456-488, amdgpu_discovery.c:120-122),
//     because the VRAM aperture is not mapped yet (amdgpu_device.c:508-509,549-563);
//   - layouts of binary_header, ip_discovery_header, die_header, ip and the signatures 0x28211407 /
//     0x53445049 (include/discovery.h:28-29,56-152); checksums are byte sums
//     (amdgpu/amdgpu_discovery.c:326-341,447-477); 64-bit bases print as low 32 bits & 0x3FFFFFFF (:1093-1095);
//   - VRAM offset 0 is system physical address GCMC_VM_FB_OFFSET << 24 (amdgpu/gfxhub_v2_1.c:118-121,
//     gmc_v10_0.c:623-624,687,721-722; mmGCMC_VM_FB_OFFSET = 0x16e7, gc_10_3_0_offset.h:3638).
//  FACT (measured on the 82X5 under Linux 6.18 with amdgpu loaded, 2026-11-19, as reported to the
//  author of this file; evidence on the machine in /mnt/dados/fzwork/evidencias/linux-amdgpu-20261119/):
//   - RCC_CONFIG_MEMSIZE = 0x800; dword 0x1260 + 0x16e7 = 0x3c0, so the carve-out starts at physical
//     0x3c0000000 and the table's physical address is 0x43fff0000;
//   - a CPU read of that position through the aperture returns 0xffffffff for every word: the
//     region is closed to the host CPU, so a physical read cannot be the source of the table;
//   - the MM_INDEX/MM_DATA read at VRAM offset 0x7fff0000 returns 28211407 00010001 04344d63 464a003c
//     ..., identical to the kernel's own copy; 0x53445049 is at byte 60.
//  HYPOTHESIS (this probe is the test):
//   - the same MM_INDEX read works under macOS with no driver attached, and nothing else uses
//     MM_INDEX meanwhile (no AMD kext is loaded in the M1 configuration; mmCopy takes no lock);
//   - memory decode is already on at publish (the comment above pciPublished in mmio.cpp says it was
//     not on the 680M). If it is off, nothing is touched and one retry runs 20 s later.
//

#include "rmb.hpp"
#include <stdarg.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <kern/thread.h>
#include <libkern/c++/OSData.h>

// Bring-up stage of the 610M port (see rmb.hpp). 0 = full driver as upstream, only with -rmbnoprobe
// and without -rmbprobe (-rmbprobe wins if both are given). Otherwise rmbstage=N: 1 (default, and
// the fallback for any other value), 2 or 3.
uint32_t rmbStage() {
	static int stage = -1;
	if (stage < 0) {
		uint32_t n = 1;
		if (!checkKernelArgument("-rmbprobe") && checkKernelArgument("-rmbnoprobe"))
			n = 0;
		else if (!lilu_get_boot_args("rmbstage", &n, sizeof(n)) || (n != 2 && n != 3))
			n = 1;
		stage = static_cast<int>(n);
	}
	return static_cast<uint32_t>(stage);
}

bool rmbProbe() { return rmbStage() != 0; }

namespace {

// 82X5, 15.8.1, 2026-11-22: only the last 14 of the ~45 probe lines reached the disk. They are printed in
// the first second, the boot msgbuf is still the small one, and disklog.cpp opens its file seconds later.
// Every probe line is therefore also kept here, and ipDiscReplay() prints them again once the file is open.
char gSaved[12288];
uint32_t gSavedLen;
void plog(const char *fmt, ...) __printflike(1, 2);
void plog(const char *fmt, ...) {
	char line[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	printf("RembrandtGfx: %s\n", line);
	size_t n = strlen(line);
	if (gSavedLen + n + 1 <= sizeof(gSaved)) {
		memcpy(gSaved + gSavedLen, line, n);
		gSavedLen += static_cast<uint32_t>(n);
		gSaved[gSavedLen++] = '\n';
	}
}

constexpr uint32_t RegMemSize = 0xde3, RegFbOffset = 0x1260 + 0x16e7;      // dword indices, read only
constexpr uint32_t RegMmIndex = 0x0, RegMmIndexHi = 0x6, RegMmData = 0x1;  // index, index hi: written; data: read
constexpr uint32_t BinSize = 10 << 10, BinTop = 64 << 10;                   // DISCOVERY_TMR_SIZE, _OFFSET
constexpr uint32_t BinSig = 0x28211407, TableSig = 0x53445049;
constexpr uint32_t MaxDies = 16, MaxIps = 256, MaxBases = 16;               // die_info[16]; log volume caps
constexpr IOOptionBits MapRo = kIOMapAnywhere | kIOMapInhibitCache | kIOMapReadOnly;

uint8_t gBin[BinSize];  // copy of the table: all parsing reads this, never the hardware
uint32_t gLen;          // bytes of gBin that were really read (<= BinSize); the rest is zero

// What the last table that passed every check listed (first MaxRecs IPs), for the stage 3 preflight.
struct IpRec { uint32_t hw, inst, major, minor, rev, bases, base[2]; };
constexpr uint32_t MaxRecs = 64;
IpRec gIps[MaxRecs];
uint32_t gIpCount;  // 0 unless parse() reached its OK line

// Is [off, off + n) inside what was read? Checked before every le16/le32/byteSum below.
bool inBin(uint32_t off, uint32_t n) { return off <= gLen && n <= gLen - off; }
uint32_t le16(uint32_t off) { return gBin[off] | static_cast<uint32_t>(gBin[off + 1]) << 8; }
uint32_t le32(uint32_t off) { return le16(off) | le16(off + 2) << 16; }
uint32_t byteSum(uint32_t off, uint32_t n) {
	uint32_t s = 0;
	for (uint32_t i = 0; i < n; i++)
		s += gBin[off + i];
	return s & 0xFFFF;
}

// THE ONLY HARDWARE WRITES OF PROBE MODE. Copies the discovery binary at VRAM offset pos into gBin
// through MM_INDEX / MM_INDEX_HI / MM_DATA, as Linux amdgpu_device_mm_access does. r = page 0 of the
// register BAR. MM_INDEX and MM_INDEX_HI are saved first (idx, hi) and written back last. Stops
// after the first word if it is not the binary signature, after the third if the size field is out
// of range, else at the binary's own size; never more than BinSize. No sleep, yield or log between
// an index write and its data read. (A template only so the userspace test can pass a fake page.)
template <typename Regs>
void mmCopy(Regs &r, uint64_t pos, uint32_t &idx, uint32_t &hi) {
	memset(gBin, 0, sizeof(gBin));
	gLen = 0;
	idx = r[RegMmIndex];
	hi = r[RegMmIndexHi];
	uint32_t limit = BinSize, curHi = ~0u;
	for (uint32_t off = 0; off < limit; off += 4) {
		uint64_t p = pos + off;
		r[RegMmIndex] = static_cast<uint32_t>(p) | 0x80000000u;
		if (static_cast<uint32_t>(p >> 31) != curHi) {
			curHi = static_cast<uint32_t>(p >> 31);
			r[RegMmIndexHi] = curHi;
		}
		uint32_t v = r[RegMmData];
		memcpy(gBin + off, &v, sizeof(v));
		gLen = off + 4;
		if (off == 0 && v != BinSig)
			break;
		if (off == 8) {  // binary_size is the high half of the third word
			if ((v >> 16) < 20 || (v >> 16) > BinSize)
				break;
			limit = ((v >> 16) + 3) & ~3u;
		}
	}
	r[RegMmIndex] = idx;
	r[RegMmIndexHi] = hi;
}

// binary_header: +0 signature, +4 version, +8 checksum of [10, size), +10 size, +12 table_list[0]
// {offset, checksum}. ip_discovery_header (80 B): +0 signature, +4 version, +6 size, +12 num_dies,
// +14 die_info[16] {id, offset}, +78 bit 0 = 64-bit bases. die_header: {id, num_ips}. ip (8 B +
// bases): hw_id, instance, num_base_address, major, minor, revision, (sub-revision/variant).
void parse(uint64_t pos) {
	gIpCount = 0;
	if (gLen < 4 || le32(0) != BinSig) {
		plog("probe: FAIL no binary signature at VRAM offset %llx: first word %08x (want %08x), %u bytes read", pos,
		    le32(0), BinSig, gLen);
		return;
	}
	uint32_t size = le16(10), sum = le16(8), tOff = le16(12), tSum = le16(14);
	if (size < 20 || size > gLen || byteSum(10, size - 10) != sum) {
		plog("probe: FAIL binary size %u checksum %04x (computed %04x), %u bytes read", size, sum,
		    size >= 20 && size <= gLen ? byteSum(10, size - 10) : 0, gLen);
		return;
	}
	if (!tOff || !inBin(tOff, 80) || le32(tOff) != TableSig) {
		plog("probe: FAIL ip table at +%x: signature %08x (want %08x)", tOff, inBin(tOff, 4) ? le32(tOff) : 0, TableSig);
		return;
	}
	uint32_t tSize = le16(tOff + 6), dies = le16(tOff + 12);
	bool b64 = gBin[tOff + 78] & 1;
	if (tSize < 80 || !inBin(tOff, tSize) || byteSum(tOff, tSize) != tSum || dies > MaxDies) {
		plog("probe: FAIL ip table size %u checksum %04x (computed %04x) dies %u", tSize, tSum,
		    tSize >= 80 && inBin(tOff, tSize) ? byteSum(tOff, tSize) : 0, dies);
		return;
	}
	plog("probe: discovery binary at VRAM offset %llx: v%u.%u size %u; ip table +%x v%u size %u dies %u base64 %u, checksums ok",
	    pos, le16(4), le16(6), size, tOff, le16(tOff + 4), tSize, dies, b64);
	uint32_t total = 0;
	for (uint32_t d = 0; d < dies; d++) {
		uint32_t dOff = le16(tOff + 14 + d * 4 + 2);
		if (!inBin(dOff, 4) || le16(dOff + 2) > MaxIps) {
			plog("probe: FAIL die %u header at +%x: outside the %u bytes read or num_ips %u > %u", d, dOff, gLen,
			    inBin(dOff, 4) ? le16(dOff + 2) : 0, MaxIps);
			return;
		}
		uint32_t ips = le16(dOff + 2), off = dOff + 4;
		plog("probe: die %u id %u at +%x num_ips %u", d, le16(dOff), dOff, ips);
		for (uint32_t i = 0; i < ips; i++, total++) {
			uint32_t nb = inBin(off, 8) ? gBin[off + 3] : 0, len = 8 + nb * (b64 ? 8 : 4);
			if (!inBin(off, len)) {
				plog("probe: FAIL die %u ip %u at +%x (%u bases) is outside the %u bytes read", d, i, off, nb, gLen);
				return;
			}
			char bases[MaxBases * 11 + 1];
			int k = 0;
			bases[0] = '\0';
			for (uint32_t b = 0; b < nb && b < MaxBases; b++)
				k += snprintf(bases + k, sizeof(bases) - k, "%s0x%08X", b ? " " : "",
				              b64 ? le32(off + 8 + b * 8) & 0x3FFFFFFF : le32(off + 8 + b * 4));
			plog("probe: ip die%u %u/%u hw_id=%u v=%u.%u.%u bases=%s%s", d, le16(off), gBin[off + 2], le16(off),
			    gBin[off + 4], gBin[off + 5], gBin[off + 6], bases, nb > MaxBases ? " ..." : "");
			if (total < MaxRecs) {
				auto base = [&](uint32_t b) { return b >= nb ? 0 : b64 ? le32(off + 8 + b * 8) & 0x3FFFFFFF : le32(off + 8 + b * 4); };
				gIps[total] = {le16(off), gBin[off + 2], gBin[off + 4], gBin[off + 5], gBin[off + 6], nb, {base(0), base(1)}};
			}
			off += len;
		}
	}
	gIpCount = total < MaxRecs ? total : MaxRecs;
	plog("probe: OK %u dies, %u ips listed", dies, total);
}

uint32_t dataU32(IORegistryEntry *e, const char *key) {
	auto d = OSDynamicCast(OSData, e->getProperty(key));
	return d && d->getLength() >= 4 ? *static_cast<const uint32_t *>(d->getBytesNoCopy()) : 0;
}

// One register (dword index) through a read-only one-page mapping of the register BAR.
bool regRead(IOMemoryDescriptor *mem, uint32_t reg, uint32_t &value) {
	uint64_t off = static_cast<uint64_t>(reg) * 4, page = off & ~0xFFFULL;
	if (page + 0x1000 > mem->getLength())
		return false;
	auto map = mem->createMappingInTask(kernel_task, 0, MapRo, page, 0x1000);
	if (!map)
		return false;
	value = *reinterpret_cast<const volatile uint32_t *>(map->getVirtualAddress() + (off & 0xFFF));
	map->release();
	return true;
}

// The table by MM_INDEX. Page 0 of the register BAR is the only mapping in this file that is not
// read-only; it exists for the duration of mmCopy and nothing else uses it for writing.
bool mmRead(IOMemoryDescriptor *mem, uint64_t pos) {
	if (mem->getLength() < 0x1000)
		return false;
	auto map = mem->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache, 0, 0x1000);
	if (!map)
		return false;
	auto r = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
	uint32_t idx = 0, hi = 0;
	mmCopy(r, pos, idx, hi);
	uint32_t idxNow = r[RegMmIndex], hiNow = r[RegMmIndexHi];
	map->release();
	plog("probe: MM_INDEX %08x MM_INDEX_HI %08x saved, %u bytes read at VRAM offset %llx, now %08x %08x: %s", idx, hi,
	    gLen, pos, idxNow, hiNow, idxNow == idx && hiNow == hi ? "restored" : "RESTORE MISMATCH");
	return true;
}

// Cross-check only: never the source of the table and not part of pass/fail. What the CPU sees at
// the table's physical address (read-only uncached mapping, as vramcrc.cpp:81-87). Linux: ffffffff.
void physPeek(uint64_t pa) {
	auto md = IOMemoryDescriptor::withPhysicalAddress(pa, 0x1000, kIODirectionIn);
	auto map = md ? md->createMappingInTask(kernel_task, 0, MapRo) : nullptr;
	if (md)
		md->release();
	if (!map) {
		plog("probe: cross-check: could not map phys %llx read-only", pa);
		return;
	}
	auto p = reinterpret_cast<const volatile uint32_t *>(map->getVirtualAddress());
	uint32_t w[4] {p[0], p[1], p[2], p[3]};
	map->release();
	plog("probe: cross-check: CPU read of phys %llx gives %08x %08x %08x %08x (Linux: ffffffff, region closed to the CPU)",
	    pa, w[0], w[1], w[2], w[3]);
}

void probe(IOService *svc, bool retry);
void readTable(IOMemoryDescriptor *regs, uint32_t bar5);

void retryThread(void *arg, wait_result_t) {
	auto svc = static_cast<IOService *>(arg);
	IOSleep(20000);
	probe(svc, true);
	svc->release();
	thread_terminate(current_thread());
}

void probe(IOService *svc, bool retry) {
	auto pci = static_cast<IOPCIDevice *>(svc);  // virtual calls only, as mmio.cpp
	IOPCIAddressSpace sp;
	sp.bits = dataU32(svc, "reg") & 0x00FFFF00;  // bus/device/function, config space
	uint32_t id = pci->configRead32(sp, static_cast<UInt8>(kIOPCIConfigVendorID)), bar[6];
	uint16_t cmd = pci->configRead16(sp, static_cast<UInt8>(kIOPCIConfigCommand));
	bool mem = cmd & kIOPCICommandMemorySpace;
	plog("probe: %04x:%04x rev %02x at %02x:%02x.%x command %04x (memory decode %s)%s", id & 0xFFFF, id >> 16,
	    pci->configRead8(sp, static_cast<UInt8>(kIOPCIConfigRevisionID)), sp.s.busNum, sp.s.deviceNum,
	    sp.s.functionNum, cmd, mem ? "on" : "OFF", retry ? ", retry +20 s" : "");
	for (uint32_t i = 0; i < 6; i++)
		bar[i] = pci->configRead32(sp, static_cast<UInt8>(kIOPCIConfigBaseAddress0 + i * 4));
	plog("probe: BAR0-5 %08x %08x %08x %08x %08x %08x", bar[0], bar[1], bar[2], bar[3], bar[4], bar[5]);
	IOMemoryDescriptor *regs = nullptr;
	// 82X5, M1 boot 2 (2026-11-20): no "device memory" line at all. IOPCIFamily builds the list in
	// IOPCIDevice::getResources(), which IOKit calls when a driver is about to probe the nub, and no
	// Apple driver matches 1002:1506 at stage 1. Ask for it here; the call returns at once when the
	// list already exists. Stage 1 only: from stage 2 on Apple's own drivers match the nub (fake
	// device-id) and IOKit builds the list for them, so this file must not get ahead of that.
	if (!svc->getDeviceMemoryCount() && rmbStage() == 1) {
		IOReturn r = svc->getResources();
		plog("probe: no device memory yet, getResources = %x, %u entries now", r, svc->getDeviceMemoryCount());
	} else if (!svc->getDeviceMemoryCount())
		plog("probe: no device memory yet, getResources not called at stage %u", rmbStage());
	for (uint32_t i = 0; i < svc->getDeviceMemoryCount() && i < 8; i++) {
		auto m = svc->getDeviceMemoryWithIndex(i);
		if (!m)
			continue;
		uint64_t pa = m->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
		plog("probe: device memory %u: phys %llx length %llx", i, pa, static_cast<uint64_t>(m->getLength()));
		if (!regs && bar[5] && !(bar[5] & 7) && pa == (bar[5] & ~0xFULL))  // BAR 5: 32-bit memory BAR
			regs = m;
	}
	if (id != 0x15061002) {
		plog("probe: not 1002:1506, registers not touched");
		return;
	}
	if (!mem) {
		// The retry is for stage 1 only: at stage 2 Apple's kexts own MM_INDEX by then.
		bool again = !retry && rmbStage() == 1;
		plog("probe: memory decode is off, registers not touched%s", again ? "; one retry in 20 s" : "");
		thread_t t;
		if (!again)
			return;
		svc->retain();
		if (kernel_thread_start(retryThread, svc, &t) == KERN_SUCCESS)
			thread_deallocate(t);
		else
			svc->release();
		return;
	}
	// Last resort: the BAR value itself. 64 KiB covers every register this file reads (highest:
	// GCMC_VM_FB_OFFSET at byte a51c); the real BAR is larger. This descriptor is ours and is
	// released when the probe ends; one taken from the device memory list belongs to the nub.
	IOMemoryDescriptor *own = nullptr;
	if (!regs && bar[5] && !(bar[5] & 7)) {
		regs = own = IOMemoryDescriptor::withPhysicalAddress(bar[5] & ~0xFULL, 0x10000, kIODirectionInOut);
		plog("probe: BAR 5 not in the device memory list, using phys %llx length 10000 directly%s",
		    static_cast<uint64_t>(bar[5] & ~0xFULL), regs ? "" : ": FAILED");
	}
	if (regs)
		readTable(regs, bar[5]);
	else
		plog("probe: FAIL register BAR 5 (%08x) has no device memory", bar[5]);
	if (own)
		own->release();
}

// Everything that touches the registers, given the descriptor of the register BAR.
void readTable(IOMemoryDescriptor *regs, uint32_t bar5) {
	uint32_t memSize = 0, fbOff = 0;
	if (!regRead(regs, RegMemSize, memSize) || !regRead(regs, RegFbOffset, fbOff)) {
		plog("probe: FAIL register BAR 5 (%08x) too small or not mappable", bar5);
		return;
	}
	plog("probe: RCC_CONFIG_MEMSIZE %08x (MB) GCMC_VM_FB_OFFSET %08x", memSize, fbOff);
	if (!memSize || memSize > 0x10000) {
		plog("probe: FAIL implausible RCC_CONFIG_MEMSIZE, nothing written");
		return;
	}
	uint64_t pos = (static_cast<uint64_t>(memSize) << 20) - BinTop;
	if (checkKernelArgument("-rmbprobero"))
		plog("probe: -rmbprobero: MM_INDEX not touched, table at VRAM offset %llx not read", pos);
	else if (!mmRead(regs, pos))
		plog("probe: FAIL could not map page 0 of the register BAR, nothing written");
	else
		parse(pos);
	if (fbOff != 0xFFFFFFFF && (fbOff & 0xFFFFFF))
		physPeek((static_cast<uint64_t>(fbOff & 0xFFFFFF) << 24) + pos);
	else
		plog("probe: cross-check skipped, implausible GCMC_VM_FB_OFFSET");
}

}  // namespace

// Called by disklog.cpp once, right after its file is open. Prints the saved lines again with a "replay:"
// mark, so the disk log has the whole probe even when the boot msgbuf dropped its first lines.
void ipDiscReplay() {
	if (!gSavedLen)
		return;
	printf("RembrandtGfx: probe: replay of the %u bytes of probe lines follows\n", gSavedLen);
	for (uint32_t i = 0, start = 0; i < gSavedLen; i++) {
		if (gSaved[i] != '\n')
			continue;
		gSaved[i] = 0;
		printf("RembrandtGfx: replay: %s\n", gSaved + start);
		gSaved[i] = '\n';
		start = i + 1;
	}
	printf("RembrandtGfx: probe: replay end\n");
}

void ipDiscProbe(IOService *svc) {
	probe(svc, false);
}

// Stage 3 preflight: is instance 0 of hwId in the table read at this boot, with this version and
// these first two base addresses (~0 = don't care)? False when no table passed its checks.
bool ipDiscIs(uint32_t hwId, uint32_t major, uint32_t minor, uint32_t rev, uint32_t base0, uint32_t base1) {
	for (uint32_t i = 0; i < gIpCount; i++) {
		auto &ip = gIps[i];
		if (ip.hw != hwId || ip.inst != 0)
			continue;
		plog("stage 3 preflight: table has hw_id %u v%u.%u.%u bases %x %x (%u), want v%u.%u.%u bases %x %x", hwId, ip.major,
		    ip.minor, ip.rev, ip.base[0], ip.base[1], ip.bases, major, minor, rev, base0, base1);
		return ip.major == major && ip.minor == minor && ip.rev == rev && (base0 == ~0u || (ip.bases >= 1 && ip.base[0] == base0)) &&
		       (base1 == ~0u || (ip.bases >= 2 && ip.base[1] == base1));
	}
	plog("stage 3 preflight: hw_id %u not in the table read at this boot (%u ips recorded)", hwId, gIpCount);
	return false;
}
