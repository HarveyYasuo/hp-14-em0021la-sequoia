# RembrandtGfx: Lilu plugin for the Radeon 680M. Same toolchain as src/hellokext (see its Makefile).
ROOT   := ../..
SDK    := ../MacKernelSDK
LILU   := ../Lilu-1.7.2/Lilu
VSMC   ?= ../VirtualSMC
LD     := $(ROOT)/build/cctools/bin/x86_64-apple-darwin19-ld
NAME   := RembrandtGfx
VER    := 0.1.0
KFLAGS := -target x86_64-apple-macos10.15 -mkernel -nostdinc -fno-builtin -fno-common -mno-red-zone -O2 \
          -fno-asynchronous-unwind-tables -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT \
          -I$(SDK)/Headers -I$(LILU) -I$(VSMC)
CXXFLAGS := $(KFLAGS) -std=c++17 -fapple-kext -nostdlib -fno-rtti -fno-exceptions \
            -fno-use-cxa-atexit -mllvm -disable-atexit-based-global-dtor-lowering \
            -DPRODUCT_NAME=$(NAME) -DMODULE_VERSION=$(VER) -Wno-deprecated-declarations
OBJS   := kern_start.o mmio.o thermal_smc.o smu.o golden.o dmub.o display.o firmware.o probe.o vmwatch.o umdpatch.o disklog.o vramcrc.o ipdisc.o fw.o plugin_start.o info.o orphan.o vcn_stub.o
# The normal build has no VCN payload dependency. Separate objects prevent a
# firmware.o compiled with the experimental macro from leaking into that build.
VCN_FIRMWARE ?= 0
ifneq ($(VCN_FIRMWARE),0)
ifneq ($(VCN_FIRMWARE),1)
$(error VCN_FIRMWARE must be 0 or 1)
endif
endif
ifeq ($(VCN_FIRMWARE),1)
OBJS := $(filter-out firmware.o probe.o vcn_stub.o,$(OBJS)) firmware_vcn.o probe_vcn.o vcn_fw.o vcn_backend.o
endif
KEXT   := $(NAME).kext/Contents

all: $(KEXT)/MacOS/$(NAME)

%.o: %.cpp rmb.hpp
	clang++ $(CXXFLAGS) -c $< -o $@
plugin_start.o: $(LILU)/Library/plugin_start.cpp
	clang++ $(CXXFLAGS) -c $< -o $@
# GC/SDMA/PSP TOC/DMUB firmware pieces, split from linux-firmware (not shipped in this repo).
# FWSET picks the chip: mendocino (Radeon 610M, this port) or yellow_carp (Radeon 680M); the file
# names come from scripts/fw-extract.py --list. A file that is missing (as .bin, .bin.zst or .bin.xz)
# stops the build, and fw/ is replaced only once every piece was extracted. `make clean` after
# changing FWSET or FWSRC.
FWSRC  ?= /usr/lib/firmware/amdgpu
FWSET  ?= mendocino
FWEXTRACT := python3 $(ROOT)/scripts/fw-extract.py --set $(FWSET)
fw/toc.bin: $(ROOT)/scripts/fw-extract.py
	@set -e; rm -rf fw fw.tmp fw.new; mkdir -p fw.tmp; \
	for b in $$($(FWEXTRACT) --list); do \
	  if [ -f "$(FWSRC)/$$b" ]; then cp "$(FWSRC)/$$b" fw.tmp/$$b; \
	  elif [ -f "$(FWSRC)/$$b.zst" ]; then zstd -qdcf "$(FWSRC)/$$b.zst" > fw.tmp/$$b; \
	  elif [ -f "$(FWSRC)/$$b.xz" ]; then xz -dc "$(FWSRC)/$$b.xz" > fw.tmp/$$b; \
	  else echo "*** RembrandtGfx: firmware $$b (or .zst/.xz) not found in $(FWSRC) (FWSET=$(FWSET)). Set FWSRC=<dir>." >&2; exit 1; fi; \
	done; \
	$(FWEXTRACT) fw.tmp fw.new; rm -rf fw.tmp; mv fw.new fw
fw/vcn.bin: fw/toc.bin $(ROOT)/scripts/prepare-vcn-firmware.py
	python3 $(ROOT)/scripts/prepare-vcn-firmware.py "$(FWSRC)/yellow_carp_vcn.bin" fw
firmware_vcn.o: firmware.cpp rmb.hpp fw.hpp
	clang++ $(CXXFLAGS) -DRMB_EXPERIMENTAL_VCN_FIRMWARE=1 -c $< -o $@
probe_vcn.o: probe.cpp rmb.hpp
	clang++ $(CXXFLAGS) -DRMB_EXPERIMENTAL_VCN_FIRMWARE=1 -c $< -o $@
vcn_backend.o: vcn_mmhub_map.hpp
vcn_fw.o: vcn_fw.s fw/vcn.bin
	clang -target x86_64-apple-macos10.15 -c $< -o $@
firmware.o: fw.hpp
fw.o: fw.s fw/toc.bin
	clang -target x86_64-apple-macos10.15 -c $< -o $@
info.o: info.c
	clang $(KFLAGS) -c $< -o $@

.vcn-build-mode: FORCE
	@if [ "$$(cat $@ 2>/dev/null)" != "$(VCN_FIRMWARE)" ]; then printf '%s\n' '$(VCN_FIRMWARE)' > $@; fi

$(NAME): $(OBJS) .vcn-build-mode
	$(LD) -arch x86_64 -kext -platform_version macos 10.15 10.15 -no_data_const -o $@ $(OBJS) $(SDK)/Library/x86_64/libkmod.a 2>&1 | grep -v 'directory not found' || true
	@test -f $@

$(KEXT)/MacOS/$(NAME): $(NAME) Info.plist
	mkdir -p $(KEXT)/MacOS && cp $(NAME) $@ && cp Info.plist $(KEXT)/Info.plist

# Every undefined symbol must come from the guest kernel or Lilu 1.7.2.
check: $(NAME)
	@m=$$(llvm-nm -u $< | sort -u | comm -23 - $(ROOT)/build/kpi/kernel.syms | comm -23 - $(ROOT)/build/kpi/lilu.syms); \
	 if [ -n "$$m" ]; then echo "unresolved: $$m"; exit 1; else echo "all symbols resolve"; fi

install: all check
	rm -rf $(ROOT)/efi/EFI/OC/Kexts/$(NAME).kext && cp -r $(NAME).kext $(ROOT)/efi/EFI/OC/Kexts/

clean:
	rm -rf *.o $(NAME) $(NAME).kext fw fw.tmp fw.new .vcn-build-mode

.PHONY: all check install clean FORCE
