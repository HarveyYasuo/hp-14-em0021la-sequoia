NAME := MendocinoTelemetry
VERSION := 0.1.1
SDK_ROOT ?= $(shell xcrun --show-sdk-path)
MAC_KERNEL_SDK ?= ../RembrandtGfx-v53-SMU-IF-PROBE/src/MacKernelSDK
LILU_ROOT ?= ../RembrandtGfx-v53-SMU-IF-PROBE/src/Lilu-1.7.2/Lilu
LD := $(shell xcrun -f ld)

KFLAGS := -target x86_64-apple-macos10.15 -mkernel -nostdinc -fno-builtin -fno-common \
	-mno-red-zone -O2 -fno-asynchronous-unwind-tables -DKERNEL -DKERNEL_PRIVATE \
	-DDRIVER_PRIVATE -DAPPLE -DNeXT -DLILU_CUSTOM_IOKIT_INIT \
	-DPRODUCT_NAME=$(NAME) -DMODULE_VERSION=$(VERSION) \
	-I$(MAC_KERNEL_SDK)/Headers -I$(LILU_ROOT)
CXXFLAGS := $(KFLAGS) -std=c++17 -fapple-kext -nostdlib -fno-rtti -fno-exceptions \
	-fno-use-cxa-atexit -mllvm -disable-atexit-based-global-dtor-lowering \
	-Wno-deprecated-declarations -Wall -Wextra
OBJS := build/MendocinoTelemetry.o build/MendocinoTelemetryUserClient.o build/LiluPlugin.o build/plugin_start.o build/info.o
CONTENTS := MendocinoTelemetry.kext/Contents

all: $(CONTENTS)/MacOS/$(NAME) build/mendocino-telemetry

build:
	mkdir -p build

build/MendocinoTelemetry.o: Sources/MendocinoTelemetry.cpp Sources/MendocinoTelemetry.hpp Shared/MendocinoCpu.h Shared/TelemetryProtocol.h | build
	clang++ $(CXXFLAGS) -c $< -o $@

build/MendocinoTelemetryUserClient.o: Sources/MendocinoTelemetryUserClient.cpp Sources/MendocinoTelemetry.hpp Shared/TelemetryProtocol.h | build
	clang++ $(CXXFLAGS) -c $< -o $@

build/LiluPlugin.o: Sources/LiluPlugin.cpp Sources/MendocinoTelemetry.hpp Shared/TelemetryProtocol.h | build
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

build/mendocino-telemetry: cli/mendocino-telemetry.c Shared/MendocinoCpu.h Shared/TelemetryProtocol.h | build
	clang -std=c11 -O2 -Wall -Wextra -Werror -isysroot $(SDK_ROOT) $< \
		-framework IOKit -framework CoreFoundation -o $@

check: all
	@if rg -ni '\bwrmsr\b|\brdmsr\b|PSTATE_CTL|CStateBaseAddr|HWCR|CPPC|SMU' Sources; then \
		echo 'Unexpected write/control path found in telemetry source'; exit 1; \
	fi
	@if nm -u $(NAME) | rg '^_?(rdmsr_carefully|_disable_preemption|_enable_preemption|cpu_number)$$'; then \
		echo 'Private XNU helpers are directly imported; Lilu symbol lookup was bypassed'; exit 1; \
	fi
	@echo 'Built bundle:'
	@file $(CONTENTS)/MacOS/$(NAME)
	@echo 'Lilu symbol names embedded for runtime lookup:'
	@strings $(CONTENTS)/MacOS/$(NAME) | rg '^(_rdmsr_carefully|__disable_preemption|__enable_preemption|_cpu_number)$$'
	@plutil -lint $(CONTENTS)/Info.plist
	@plutil -lint Info.plist

clean:
	rm -rf build $(NAME) $(NAME).kext

.PHONY: all check clean
