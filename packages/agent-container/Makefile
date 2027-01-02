ROOT := $(abspath ../..)
NDK ?= $(ROOT)/.toolchains/android-ndk-r30/toolchains/llvm/prebuilt/linux-x86_64
API ?= 35
ARM64_CC ?= $(NDK)/bin/aarch64-linux-android$(API)-clang
X86_64_CC ?= $(NDK)/bin/x86_64-linux-android$(API)-clang
CFLAGS ?= -O2 -Wall -Wextra -I binder
BUILD := build

.PHONY: binderd-arm64 binderd-x86_64 clean

binderd-arm64:
	@mkdir -p $(BUILD)
	$(ARM64_CC) $(CFLAGS) binder/binderd.c -o $(BUILD)/binderd-arm64
	@echo "$(BUILD)/binderd-arm64"

binderd-x86_64:
	@mkdir -p $(BUILD)
	$(X86_64_CC) $(CFLAGS) binder/binderd.c -o $(BUILD)/binderd-x86_64
	@echo "$(BUILD)/binderd-x86_64"

clean:
	rm -rf $(BUILD)
