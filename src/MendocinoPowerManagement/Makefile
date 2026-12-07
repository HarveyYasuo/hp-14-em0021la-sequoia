NAME := MendocinoPowerManagement
VERSION := 0.4.2
SDK_ROOT ?= $(shell xcrun --show-sdk-path)
MAC_KERNEL_SDK ?= ../../../../build/RembrandtGfx-v53-SMU-IF-PROBE/src/MacKernelSDK
LILU_ROOT ?= $(MAC_KERNEL_SDK)/../Lilu-1.7.2/Lilu/Lilu
LD := $(shell xcrun -f ld)

KFLAGS := -target x86_64-apple-macos10.15 -mkernel -nostdinc -fno-builtin -fno-common \
	-mno-red-zone -O2 -fno-asynchronous-unwind-tables -DKERNEL -DKERNEL_PRIVATE \
	-DDRIVER_PRIVATE -DAPPLE -DNeXT -DLILU_CUSTOM_IOKIT_INIT \
	-DPRODUCT_NAME=$(NAME) -DMODULE_VERSION=$(VERSION) \
	-I$(MAC_KERNEL_SDK)/Headers -I$(LILU_ROOT)
CXXFLAGS := $(KFLAGS) -std=c++17 -fapple-kext -nostdlib -fno-rtti -fno-exceptions \
	-fno-use-cxa-atexit -mllvm -disable-atexit-based-global-dtor-lowering \
	-Wno-deprecated-declarations -Wall -Wextra
OBJS := build/MendocinoPowerManagement.o build/MendocinoPowerManagementUserClient.o \
	build/MendocinoCppcEpp.o build/LiluPlugin.o build/plugin_start.o build/info.o
CONTENTS := MendocinoPowerManagement.kext/Contents

all: $(CONTENTS)/MacOS/$(NAME) build/mendocino-pmctl

build:
	mkdir -p build

build/MendocinoPowerManagement.o: Sources/MendocinoPowerManagement.cpp Sources/MendocinoPowerManagement.hpp Shared/IdleProtocol.h ../MendocinoTelemetry/Shared/MendocinoCpu.h | build
	clang++ $(CXXFLAGS) -c $< -o $@

build/MendocinoPowerManagementUserClient.o: Sources/MendocinoPowerManagementUserClient.cpp Sources/MendocinoPowerManagement.hpp Shared/IdleProtocol.h | build
	clang++ $(CXXFLAGS) -c $< -o $@

build/MendocinoCppcEpp.o: Sources/MendocinoCppcEpp.cpp Sources/MendocinoPowerManagement.hpp Shared/IdleProtocol.h ../MendocinoTelemetry/Shared/MendocinoCpu.h | build
	clang++ $(CXXFLAGS) -c $< -o $@

build/LiluPlugin.o: Sources/LiluPlugin.cpp Sources/MendocinoPowerManagement.hpp | build
	clang++ $(CXXFLAGS) -c $< -o $@

build/plugin_start.o: $(LILU_ROOT)/Library/plugin_start.cpp | build
	clang++ $(CXXFLAGS) -c $< -o $@

build/info.o: info.c | build
	clang $(KFLAGS) -fno-common -c $< -o $@

$(NAME): $(OBJS)
	$(LD) -arch x86_64 -kext -platform_version macos 10.15 10.15 -no_data_const \
		-o $@ $^ $(MAC_KERNEL_SDK)/Library/x86_64/libkmod.a

$(CONTENTS)/MacOS/$(NAME): $(NAME) Info.plist
	mkdir -p $(CONTENTS)/MacOS
	cp $(NAME) $@
	cp Info.plist $(CONTENTS)/Info.plist

build/mendocino-pmctl: cli/mendocino-pmctl.c Shared/IdleProtocol.h | build
	clang -std=c11 -O2 -Wall -Wextra -Werror -isysroot $(SDK_ROOT) $< \
		-framework IOKit -o $@

check: all
	@if rg -ni '\bpmUnRegister\s*\(|\bwrmsr\b|\brdmsr\b|\binw\b|\binl\b|\boutb\b|\boutw\b|\boutl\b|0xF2|0x50' Sources; then \
		echo 'Forbidden unregister, MSR access, non-C2 port I/O, MWAIT hint, or control path found'; exit 1; \
	fi
	@if [ "$$(rg -o '"mwait"' Sources/MendocinoPowerManagement.cpp | wc -l | tr -d ' ')" != 1 ] || \
	   [ "$$(rg -o '"monitor"' Sources/MendocinoPowerManagement.cpp | wc -l | tr -d ' ')" != 1 ]; then \
		echo 'Expected exactly one guarded MONITOR/MWAIT instruction pair'; exit 1; \
	fi
	@if [ "$$(rg -o '"inb %w1, %0"' Sources/MendocinoPowerManagement.cpp | wc -l | tr -d ' ')" != 1 ] || \
	   ! rg -q 'kC2SystemIoPort = 0x414U' Sources/MendocinoPowerManagement.cpp || \
	   ! rg -q 'kC2TargetResidencyNs = 36000ULL' Sources/MendocinoPowerManagement.cpp || \
	   ! rg -q 'rtcDeadline' Sources/MendocinoPowerManagement.cpp || \
	   ! rg -q 'rtcPop' Sources/MendocinoPowerManagement.cpp; then \
		echo 'C2 must use exactly one read from ACPI port 0x414 with bounded deadline checks'; exit 1; \
	fi
	@if nm -u $(NAME) | rg '^_?(pmKextRegister|pmUnRegister|pmDispatch|pmInitDone|cpu_number)$$'; then \
		echo 'Private XNU symbols must be resolved by Lilu, not imported directly'; exit 1; \
	fi
	plutil -lint $(CONTENTS)/Info.plist
	plutil -lint Info.plist
	file $(CONTENTS)/MacOS/$(NAME)
	strings $(CONTENTS)/MacOS/$(NAME) | rg '^(_pmKextRegister|_pmDispatch|_pmInitDone|_cpu_number|_rdmsr_carefully|_wrmsr_carefully|_mp_cpus_call)$$'

clean:
	rm -rf build $(NAME) $(NAME).kext

.PHONY: all check clean

