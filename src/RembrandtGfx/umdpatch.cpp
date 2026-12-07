//
//  Finder/zip/exe icon scramble: Apple's AMDRadeonX6000MTLDriver (dyld shared cache) gives every
//  64KB-swizzled surface a pipe/bank XOR (addrlib Gfx10 HwlComputePipeBankXor), and the managed
//  upload path and the GPU disagree about it on Rembrandt → textures ≥72 px land XOR-shifted.
//  textest `x` (in-process patch, 2026-10-24) proved pipeBankXor 0 makes every path correct.
//  Here the same 8 bytes are patched system-wide in every code page the kernel validates
//  (cs_validate_page, like Lilu's slow user patcher; on 15.0 x86 whole 4K pages never go through
//  cs_validate_range, that is only the sub-page chunk path). `-rmbxor0` opts in at stage 3.
//  `-rmbnoxor0` keeps Apple's code even when the opt-in is present.
//

#include <Headers/kern_api.hpp>
#include <Headers/kern_mach.hpp>
#include "rmb.hpp"

namespace {

// movslq (%rdi,%rax,4),%rax; add %rdi,%rax; mov 4(%rsi),%esi; and $7,%esi;
// [mov (%rax,%rsi,4),%eax; add $2,%cl; shl %cl,%eax] -> xor %eax,%eax + nops; mov %eax,4(%rdx)
const uint8_t xorPat[] {0x48, 0x63, 0x04, 0x87, 0x48, 0x01, 0xf8, 0x8b, 0x76, 0x04, 0x83, 0xe6, 0x07, 0x8b,
                        0x04, 0xb0, 0x80, 0xc1, 0x02, 0xd3, 0xe0, 0x89, 0x42, 0x04};
const uint8_t xorRep[] {0x31, 0xc0, 0x0f, 0x1f, 0x40, 0x00, 0x66, 0x90};
constexpr size_t xorRepOff = 13;

// Patch 0030 (-rmbwalkfence2): PA_SC_MODE_CNTL_1.WALK_FENCE_SIZE (bits 6:4) is a constant 3 in the UMD,
// right for 4 tile pipes (Navi 23, 680M); Mesa uses 2 when num_tile_pipes == 2 (si_state.c:3309), and the
// 610M has 2 pipes (GB_ADDR_CONFIG 0x41). Both sites are unique in AMDRadeonX6000MTLDriver (15.8.1):
//   amdMtl_GFX10_InitRenderPipelineHwCtxRegs: movq $0x60201b8,0x48(%rbx)  -> 0x60201a8
//   Gfx10BltDrawRegs::InitContextRegs:        orl  $0x60201b0,%ecx        -> 0x60201a0
struct WfPat {
	uint8_t pat[18];
	size_t len, off;
	uint8_t from, to;
	const char *name;
	int arg;  // 0 = -rmbwalkfence2, 1 = -rmbpclines256, 2 = -rmbnobinning, 3 = -rmbpcalloc7e (2, 3: full replacement in rep)
	uint8_t rep[18];
};
const WfPat wfPats[] {
	{{0x48, 0xc7, 0x43, 0x48, 0xb8, 0x01, 0x02, 0x06}, 8, 4, 0xb8, 0xa8, "render pipeline", 0},
	{{0x81, 0xc9, 0xb0, 0x01, 0x02, 0x06}, 6, 2, 0xb0, 0xa0, "blt draw", 0},
	// Patch 0031 (-rmbpclines256): gfx10_HwInfoInitData +0xac = min(512*numSE - 1, 0x3ff) feeds
	// GE_PC_ALLOC.NUM_PC_LINES (0x3ff in the IB = OVERSUB_EN + 512 lines); the Mendocino has 256 parameter
	// cache lines (Mesa ac_gpu_info.c). mov 0x78(%rdi),%eax; mov %eax,%ecx; shl $9,%ecx -> shl $8,%ecx
	{{0x8b, 0x47, 0x78, 0x89, 0xc1, 0xc1, 0xe1, 0x09, 0xff, 0xc9, 0xba, 0xff, 0x03, 0x00, 0x00}, 15, 7, 0x09, 0x08,
	 "GE_PC_ALLOC lines 512 -> 256", 1},
	// Patch 0032 (-rmbnobinning): amdMtl_GFX10_UpdatePrimBatchBinning builds PA_SC_BINNER_CNTL_0 from
	// mov $0x19ffe000,%ecx / mov $0x187fe000,%edx (BINNING_MODE 0, PERSISTENT_STATES_PER_BIN 0x1f); the
	// Mesa disables binning on small chips' hangs and uses mode 2 when off (si_state_binning.c:409-425).
	// -> mov $0x19fc0002 / $0x187c0002: BINNING_MODE 2 (DISABLE_BINNING_USE_NEW_SC), states per bin 0.
	{{0xb9, 0x00, 0xe0, 0xff, 0x19, 0xba, 0x00, 0xe0, 0x7f, 0x18, 0x0f, 0x44, 0xd1}, 13, 0, 0, 0,
	 "PA_SC_BINNER_CNTL_0 binning off (mode 2)", 2,
	 {0xb9, 0x02, 0x00, 0xfc, 0x19, 0xba, 0x02, 0x00, 0x7c, 0x18, 0x0f, 0x44, 0xd1}},
	// Patch 0035 (-rmbpcalloc7e): amdMtl_GFX10_InitStaticHwRegs (0x7ffb08cfb698, 15.8.1) builds GE_PC_ALLOC as
	//   movl $0x3ff,%eax; andl 0xac(%rdi),%eax; leal 0x1(,%rax,2),%eax; movl %eax,0x10(%rcx)
	// = (HwInfo+0xac lines << 1) | OVERSUB_EN 1, always (0x3ff in the IB; 0x1ff with -rmbpclines256). Mesa on
	// the Mendocino (legacy VS) programs 0x7e: pc_lines 256 (ac_gpu_info.c:1403-1406), NUM_PC_LINES(256/4 - 1)
	// and OVERSUB_EN(late_alloc > 0) = 0, late alloc being 0 for <= 2 CUs/SA (si_state_shaders.cpp:1526,
	// ac_shader_util.c:998-1000). Apple turns oversubscription on with late alloc 0, only on this chip.
	// -> movl $0x3f; leal 0x0(,%rax,2): (0x1ff & 0x3f) << 1 = 0x7e. The 18 bytes are unique in the driver.
	{{0xb8, 0xff, 0x03, 0x00, 0x00, 0x23, 0x87, 0xac, 0x00, 0x00, 0x00, 0x8d, 0x04, 0x45, 0x01, 0x00, 0x00, 0x00}, 18, 0, 0, 0,
	 "GE_PC_ALLOC 0x3ff -> 0x7e (OVERSUB_EN 0, 64 lines, as Mesa)", 3,
	 {0xb8, 0x3f, 0x00, 0x00, 0x00, 0x23, 0x87, 0xac, 0x00, 0x00, 0x00, 0x8d, 0x04, 0x45, 0x00, 0x00, 0x00, 0x00}},
};
bool gDoXor, gDoWf, gDoPc, gDoNoBin, gDoPcAlloc;
uint32_t gWfPatched;

mach_vm_address_t orgCsValidateRange;
mach_vm_address_t orgCsValidatePage;
uint32_t gXorPatched;

void writeRep(uint8_t *at, const char *how, size_t off) {
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) {
		LOG("umd: no write access for pipeBankXor patch");
		return;
	}
	memcpy(at, xorRep, sizeof(xorRep));
	MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	if (++gXorPatched <= 4)
		LOG("umd: HwlComputePipeBankXor patched -> pipeBankXor 0 (%s, page off 0x%lx, %zu bytes, #%u)", how,
		    (unsigned long)off, sizeof(xorRep), gXorPatched);
}

void patchWalkFence(uint8_t *p, size_t size) {
	for (auto &w : wfPats) {
		if ((w.arg == 0 && !gDoWf) || (w.arg == 1 && !gDoPc) || (w.arg == 2 && !gDoNoBin) || (w.arg == 3 && !gDoPcAlloc) ||
		    size < w.len)
			continue;
		for (size_t o = 0, end = size - w.len; o <= end; o++) {
			if (p[o] != w.pat[0] || memcmp(p + o, w.pat, w.len))
				continue;
			if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) {
				LOG("umd: no write access for walk fence patch");
				return;
			}
			if (w.arg >= 2)
				memcpy(p + o, w.rep, w.len);
			else
				p[o + w.off] = w.to;
			MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
			if (++gWfPatched <= 8)
				LOG("umd: %s (%s, page off 0x%lx, #%u)",
				    w.arg == 3 ? "InitStaticHwRegs" : w.arg == 2 ? "UpdatePrimBatchBinning" : w.arg ? "HwInfo +0xac" :
				    "PA_SC_MODE_CNTL_1 WALK_FENCE_SIZE 3 -> 2",
				    w.name, (unsigned long)o, gWfPatched);
		}
	}
}

void patchPage(const void *data, size_t size) {
	auto p = static_cast<uint8_t *>(const_cast<void *>(data));
	if (p && (gDoWf || gDoPc || gDoNoBin || gDoPcAlloc))
		patchWalkFence(p, size);
	if (!gDoXor || !p || size < sizeof(xorPat))
		return;
	// 15.0 UMD: the pattern sits at page offset 0xbfc, i.e. it straddles a 4K page boundary and each
	// page is validated alone → match the pattern's tail at the start of the range (k cut bytes, the
	// replaced bytes are all in this page while k <= xorRepOff; every such tail is unique in the UMD).
	for (size_t k = 1; k <= xorRepOff; k++) {
		if (!memcmp(p, xorPat + k, sizeof(xorPat) - k)) {
			if (memcmp(p + xorRepOff - k, xorRep, sizeof(xorRep)))
				writeRep(p + xorRepOff - k, "split", xorRepOff - k);
			break;
		}
	}
	for (size_t o = 0, end = size - sizeof(xorPat); o <= end; o++) {
		if (p[o] != 0x48 || memcmp(p + o, xorPat, sizeof(xorPat)))
			continue;
		writeRep(p + o + xorRepOff, "whole", o + xorRepOff);
	}
}

boolean_t wrapCsValidateRange(void *vp, memory_object_t pager, memory_object_offset_t off, const void *data,
                              vm_size_t size, unsigned *tainted) {
	boolean_t res = FunctionCast(wrapCsValidateRange, orgCsValidateRange)(vp, pager, off, data, size, tainted);
	if (res)
		patchPage(data, size);
	return res;
}

// xnu-11215: void cs_validate_page(vp, pager, page_offset, data, int *validated_p, int *tainted_p, int *nx_p)
void wrapCsValidatePage(void *vp, memory_object_t pager, memory_object_offset_t off, const void *data,
                        int *validated, int *tainted, int *nx) {
	FunctionCast(wrapCsValidatePage, orgCsValidatePage)(vp, pager, off, data, validated, tainted, nx);
	if (validated && *validated && tainted && !*tainted)
		patchPage(data, PAGE_SIZE);
}

}  // namespace

void umdRoute(KernelPatcher &patcher) {
	const uint32_t stage = rmbStage();
	const bool xorOptIn = stage == 3 && checkKernelArgument("-rmbxor0");
	gDoXor = (stage == 0 || xorOptIn) && !checkKernelArgument("-rmbnoxor0");
	if (xorOptIn)
		LOG("umd: stage 3 -rmbxor0 %s", gDoXor ? "requested" : "overridden by -rmbnoxor0");
	gDoWf = checkKernelArgument("-rmbwalkfence2");  // patch 0030, also in probe stages
	gDoPc = checkKernelArgument("-rmbpclines256");  // patch 0031
	gDoNoBin = checkKernelArgument("-rmbnobinning");  // patch 0032
	gDoPcAlloc = checkKernelArgument("-rmbpcalloc7e");  // patch 0035 (independent of 0031: other site)
	if (!gDoXor && !gDoWf && !gDoPc && !gDoNoBin && !gDoPcAlloc)
		return;
	KernelPatcher::RouteRequest req[] {
		{"_cs_validate_page", wrapCsValidatePage, orgCsValidatePage},
		{"_cs_validate_range", wrapCsValidateRange, orgCsValidateRange},
	};
	if (!patcher.routeMultipleLong(KernelPatcher::KernelID, req, arrsize(req)))
		LOG("umd: failed to route cs_validate_page/range (err %d)", patcher.getError());
	else
		LOG("umd: page patch installed (cs_validate_page + range): pipeBankXor 0 %s, walk fence 2 %s, pc lines 256 %s, binning off %s, pc alloc 0x7e %s",
		    gDoXor ? "on" : "off", gDoWf ? "on" : "off", gDoPc ? "on" : "off", gDoNoBin ? "on" : "off",
		    gDoPcAlloc ? "on" : "off");
	patcher.clearError();
}
