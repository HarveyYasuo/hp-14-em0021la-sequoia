// Optional AMD payload, validated by scripts/prepare-vcn-firmware.py.
// Not assembled or linked in a conventional build. AMD license retained locally.
	.section __DATA,__const
	.globl _fw_apu_vcn, _fw_apu_vcn_end
	.p2align 8
_fw_apu_vcn:
	.incbin "fw/vcn.bin"
_fw_apu_vcn_end:
