#pragma once
// Firmware blobs embedded by fw.s (the set chosen by FWSET at build time).
#define FW_DECL(n) extern "C" const uint8_t fw_apu_##n[], fw_apu_##n##_end[];
FW_DECL(me)
FW_DECL(pfp)
FW_DECL(ce)
FW_DECL(mec)
FW_DECL(mec_jt)
FW_DECL(rlc)
FW_DECL(srlist_cntl)
FW_DECL(srlist_gpm)
FW_DECL(srlist_srm)
FW_DECL(rlc_iram)
FW_DECL(rlc_dram)
FW_DECL(sdma)
FW_DECL(toc)
FW_DECL(dmcub)
#if defined(RMB_EXPERIMENTAL_VCN_FIRMWARE)
FW_DECL(vcn)
#endif
#define FW_SIZE(n) static_cast<uint32_t>(fw_apu_##n##_end - fw_apu_##n)
// "set=<name> <slot>=<file>:<ucode version>[/<feature version>]:<file size> ...", NUL-terminated.
extern "C" const char fw_apu_manifest[];
