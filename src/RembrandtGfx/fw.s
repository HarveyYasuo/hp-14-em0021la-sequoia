// The APU's firmware pieces (FWSET in the Makefile: mendocino = Radeon 610M, yellow_carp = Radeon
// 680M), split from /usr/lib/firmware/amdgpu by scripts/fw-extract.py. AMD's redistributable
// firmware; kept local to this machine. fw/manifest.txt names the set and the file versions.
	.section __DATA,__const
	.globl _fw_apu_me, _fw_apu_me_end
	.p2align 8
_fw_apu_me:
	.incbin "fw/me.bin"
_fw_apu_me_end:
	.globl _fw_apu_pfp, _fw_apu_pfp_end
	.p2align 8
_fw_apu_pfp:
	.incbin "fw/pfp.bin"
_fw_apu_pfp_end:
	.globl _fw_apu_ce, _fw_apu_ce_end
	.p2align 8
_fw_apu_ce:
	.incbin "fw/ce.bin"
_fw_apu_ce_end:
	.globl _fw_apu_mec, _fw_apu_mec_end
	.p2align 8
_fw_apu_mec:
	.incbin "fw/mec.bin"
_fw_apu_mec_end:
	.globl _fw_apu_mec_jt, _fw_apu_mec_jt_end
	.p2align 8
_fw_apu_mec_jt:
	.incbin "fw/mec_jt.bin"
_fw_apu_mec_jt_end:
	.globl _fw_apu_rlc, _fw_apu_rlc_end
	.p2align 8
_fw_apu_rlc:
	.incbin "fw/rlc.bin"
_fw_apu_rlc_end:
	.globl _fw_apu_srlist_cntl, _fw_apu_srlist_cntl_end
	.p2align 8
_fw_apu_srlist_cntl:
	.incbin "fw/srlist_cntl.bin"
_fw_apu_srlist_cntl_end:
	.globl _fw_apu_srlist_gpm, _fw_apu_srlist_gpm_end
	.p2align 8
_fw_apu_srlist_gpm:
	.incbin "fw/srlist_gpm.bin"
_fw_apu_srlist_gpm_end:
	.globl _fw_apu_srlist_srm, _fw_apu_srlist_srm_end
	.p2align 8
_fw_apu_srlist_srm:
	.incbin "fw/srlist_srm.bin"
_fw_apu_srlist_srm_end:
	.globl _fw_apu_rlc_iram, _fw_apu_rlc_iram_end
	.p2align 8
_fw_apu_rlc_iram:
	.incbin "fw/rlc_iram.bin"
_fw_apu_rlc_iram_end:
	.globl _fw_apu_rlc_dram, _fw_apu_rlc_dram_end
	.p2align 8
_fw_apu_rlc_dram:
	.incbin "fw/rlc_dram.bin"
_fw_apu_rlc_dram_end:
	.globl _fw_apu_sdma, _fw_apu_sdma_end
	.p2align 8
_fw_apu_sdma:
	.incbin "fw/sdma.bin"
_fw_apu_sdma_end:
	.globl _fw_apu_toc, _fw_apu_toc_end
	.p2align 8
_fw_apu_toc:
	.incbin "fw/toc.bin"
_fw_apu_toc_end:
	.globl _fw_apu_dmcub, _fw_apu_dmcub_end
	.p2align 8
_fw_apu_dmcub:
	.incbin "fw/dmcub.bin"
_fw_apu_dmcub_end:
	.globl _fw_apu_manifest
_fw_apu_manifest:
	.incbin "fw/manifest.txt"
	.byte 0
