# eenk-dessen — Ink interactive fiction player for the dessen RV32IM sandbox
#
# Targets:
#   make              Build build/eenk.bin (1 MiB guest RAM, desktop-runner compatible)
#   make device       Build 4 MiB PSRAM app.bin into eenk.crosspoint-plugin/ & stage build/sd/plugins/eenk/
#   make runner       Build the desktop dessen runner (deps/dessen/build/dessen)
#   make verify-isa   Assert every instruction in build/eenk.elf is legal RV32IM
#   make check-hub    Validate eenk.crosspoint-plugin/ against the CrossPoint Plugin Hub contract
#   make size         Show ELF section sizes and binary footprint
#   make test         Run smoke tests in the desktop runner (with PNG snapshot)
#   make screenshots  Generate deterministic e-ink screenshots in docs/screenshots/
#   make clean        Remove build artifacts

DESSEN_DIR  ?= deps/dessen
FREEINK_SDK ?= deps/freeink-sdk
EENK_DIR    ?= deps/eenk
EENK_ZCORE_DIR ?= $(EENK_DIR)/lib/EenkZCore
INKCPP_DIR  ?= deps/inkcpp

# Guest memory size in bytes:
#   1048576 (1 MiB) fits the unmodified dessen desktop runner (host/Session.cpp)
#   4194304 (4 MiB) matches CrossPoint's BOARD_HAS_PSRAM cap (DessenAppActivity.h)
APP_MEM   ?= 1048576
APP_STACK ?= 32768

# Discover PlatformIO's RISC-V GCC (prefer the newest toolchain with rv32i/no-rtti multilibs).
TOOLCHAIN_BIN ?= $(shell \
  for d in $(wildcard $(HOME)/.platformio/packages/toolchain-riscv32-esp*/bin); do \
    if [ -x "$$d/riscv32-esp-elf-g++" ]; then \
      if "$$d/riscv32-esp-elf-g++" --version | grep -q "14\."; then echo "$$d"; exit 0; fi; \
    fi; \
  done; \
  for d in $(wildcard $(HOME)/.platformio/packages/toolchain-riscv32-esp*/bin); do \
    if [ -x "$$d/riscv32-esp-elf-g++" ]; then echo "$$d"; exit 0; fi; \
  done)

RISCV_PREFIX ?= $(if $(TOOLCHAIN_BIN),$(TOOLCHAIN_BIN)/riscv32-esp-elf-,riscv32-unknown-elf-)
CC      := $(RISCV_PREFIX)gcc
CXX     := $(RISCV_PREFIX)g++
OBJCOPY := $(RISCV_PREFIX)objcopy
OBJDUMP := $(RISCV_PREFIX)objdump
SIZE    := $(RISCV_PREFIX)size

# Locate pure-RV32I (uncompressed, soft-float, no-rtti) multilib directories so
# zero RV32C/RV32F/RV32A instructions leak in from libgcc / libc / libstdc++.
SYSROOT_LIB := $(dir $(shell $(CXX) -march=rv32i_zicsr_zifencei -mabi=ilp32 -fno-rtti -print-file-name=libc_nano.a 2>/dev/null))
ifeq ($(SYSROOT_LIB),./)
  SYSROOT_LIB := $(dir $(shell $(CXX) -march=rv32i -mabi=ilp32 -fno-rtti -print-file-name=libc_nano.a 2>/dev/null))
endif
LIBGCC_PATH := $(shell $(CXX) -march=rv32i_zicsr_zifencei -mabi=ilp32 -fno-rtti -print-libgcc-file-name 2>/dev/null)
ifeq ($(wildcard $(LIBGCC_PATH)),)
  LIBGCC_PATH := $(shell $(CXX) -march=rv32i -mabi=ilp32 -fno-rtti -print-libgcc-file-name)
endif

OUT := build

# Common RV32IM freestanding flags (no compressed instructions, no hardware float, no relax)
ARCH_FLAGS := -march=rv32im -mabi=ilp32 -mno-relax -msave-restore
OPT_FLAGS  := -Os -ffunction-sections -fdata-sections \
              -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
              -fno-tree-loop-distribute-patterns -fno-isolate-erroneous-paths-dereference

INCLUDES := -Isrc \
            -I$(DESSEN_DIR)/sdk \
            -I$(FREEINK_SDK)/libs/book/FreeInkBook/include \
            -I$(EENK_DIR)/lib/EenkCore/src \
            -I$(EENK_ZCORE_DIR)/src \
            -I$(EENK_DIR)/lib/Utf8/src \
            -I$(INKCPP_DIR) \
            -I$(INKCPP_DIR)/inkcpp/include \
            -I$(INKCPP_DIR)/shared/public \
            -I$(INKCPP_DIR)/shared/private

CFLAGS   := $(ARCH_FLAGS) $(OPT_FLAGS) -MMD -MP -Wall -Wextra $(INCLUDES)
CXXFLAGS := $(ARCH_FLAGS) $(OPT_FLAGS) -MMD -MP -std=gnu++17 \
            -fno-exceptions -fno-rtti -fno-threadsafe-statics \
            -Wall -Wextra $(INCLUDES)

INKCPP_CXXFLAGS := $(CXXFLAGS) -DINKCPP_NO_STD -DINKCPP_NO_RTTI -DINKCPP_NO_EXCEPTIONS \
                   -DPLATFORM_ESP32 -Wno-unused-parameter -Wno-sign-compare -Wno-ignored-qualifiers \
                   -Wno-class-memaccess

LDFLAGS := $(ARCH_FLAGS) -nostartfiles -nodefaultlibs \
           -T src/runtime/app.ld \
           -Wl,--defsym=APP_MEM=$(APP_MEM) \
           -Wl,--defsym=APP_STACK=$(APP_STACK) \
           -Wl,--wrap=_ZN3ink9hash_dataEPKhj \
           -Wl,--gc-sections -Wl,--no-relax -Wl,--no-warn-rwx-segments \
           -Wl,-Map=$(OUT)/eenk.map

# Link pure-RV32I libraries (no compressed instructions!)
LDLIBS := -Wl,--start-group \
          $(SYSROOT_LIB)libstdc++.a \
          $(SYSROOT_LIB)libm_nano.a \
          $(SYSROOT_LIB)libc_nano.a \
          $(LIBGCC_PATH) \
          -Wl,--end-group

# Sources
APP_ASM_SRCS := src/runtime/crt0.S
APP_CXX_SRCS := $(wildcard src/*.cpp) $(wildcard src/i18n/*.cpp) $(wildcard src/runtime/*.cpp)

MINIZ_SRC     := $(FREEINK_SDK)/libs/book/FreeInkBook/src/vendor/miniz_impl.c
EENKCORE_SRCS := $(wildcard $(EENK_DIR)/lib/EenkCore/src/eenk/*.cpp)
EENKZ_SRCS    := $(wildcard $(EENK_ZCORE_DIR)/src/eenk/*.cpp)
UTF8_SRCS     := $(EENK_DIR)/lib/Utf8/src/Utf8.cpp

INKCPP_SRCS := $(wildcard $(INKCPP_DIR)/inkcpp/*.cpp) \
               $(wildcard $(INKCPP_DIR)/inkcpp/collections/*.cpp)

OBJS := $(patsubst %.S,$(OUT)/obj/%.o,$(APP_ASM_SRCS)) \
        $(patsubst %.cpp,$(OUT)/obj/%.o,$(APP_CXX_SRCS)) \
        $(OUT)/obj/miniz/miniz_impl.o \
        $(patsubst $(EENK_DIR)/%.cpp,$(OUT)/obj/eenk/%.o,$(EENKCORE_SRCS)) \
        $(patsubst $(EENK_ZCORE_DIR)/%.cpp,$(OUT)/obj/eenkz/%.o,$(EENKZ_SRCS)) \
        $(patsubst $(EENK_DIR)/%.cpp,$(OUT)/obj/eenk/%.o,$(UTF8_SRCS)) \
        $(patsubst $(INKCPP_DIR)/%.cpp,$(OUT)/obj/inkcpp/%.o,$(INKCPP_SRCS))

RUNNER := $(DESSEN_DIR)/build/dessen
PLUGIN_DIR := eenk.crosspoint-plugin

.PHONY: all runner verify-isa check-hub size device test screenshots clean

all: $(OUT)/eenk.bin

$(DESSEN_DIR)/sdk/dessen_calls.h: $(DESSEN_DIR)/abi/freeink.api
	python3 $(DESSEN_DIR)/tools/gen_api.py

$(OUT)/obj/%.o: %.S $(DESSEN_DIR)/sdk/dessen_calls.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT)/obj/%.o: %.cpp $(DESSEN_DIR)/sdk/dessen_calls.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/obj/miniz/miniz_impl.o: $(MINIZ_SRC)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Wno-implicit-fallthrough -c $< -o $@

$(OUT)/obj/eenk/%.o: $(EENK_DIR)/%.cpp $(DESSEN_DIR)/sdk/dessen_calls.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -DINKCPP_NO_STD -DINKCPP_NO_RTTI -DINKCPP_NO_EXCEPTIONS -DPLATFORM_ESP32 -c $< -o $@

$(OUT)/obj/eenkz/%.o: $(EENK_ZCORE_DIR)/%.cpp $(DESSEN_DIR)/sdk/dessen_calls.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/obj/inkcpp/%.o: $(INKCPP_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(INKCPP_CXXFLAGS) -c $< -o $@

$(OUT)/eenk.elf: $(OBJS) src/runtime/app.ld
	@mkdir -p $(OUT)
	$(CXX) $(LDFLAGS) $(OBJS) $(LDLIBS) -o $@

$(OUT)/eenk.bin: $(OUT)/eenk.elf
	$(OBJCOPY) -O binary $< $@
	@ls -lh $@

runner:
	$(MAKE) -C $(DESSEN_DIR) FREEINK_SDK=../freeink-sdk build/dessen

size: $(OUT)/eenk.elf $(OUT)/eenk.bin
	$(SIZE) $(OUT)/eenk.elf
	@ls -lh $(OUT)/eenk.bin

# Verify every instruction in .text is valid 32-bit RV32IM (no RVC, RV32F, RV32A, CSR, FENCE.I).
verify-isa: $(OUT)/eenk.elf
	python3 tools/verify_isa.py $(OBJDUMP) $(OUT)/eenk.elf

$(OUT)/eenk-device.elf: $(OBJS) src/runtime/app.ld
	@mkdir -p $(OUT)
	$(CXX) $(ARCH_FLAGS) -nostartfiles -nodefaultlibs -T src/runtime/app.ld \
	  -Wl,--defsym=APP_MEM=4194304 -Wl,--defsym=APP_STACK=$(APP_STACK) \
	  -Wl,--wrap=_ZN3ink9hash_dataEPKhj \
	  -Wl,--gc-sections -Wl,--no-relax -Wl,--no-warn-rwx-segments \
	  -Wl,-Map=$(OUT)/eenk-device.map $(OBJS) $(LDLIBS) -o $@

check-hub:
	python3 tools/check_hub_contract.py .

device: $(OUT)/eenk-device.elf
	python3 tools/verify_isa.py $(OBJDUMP) $(OUT)/eenk-device.elf
	$(OBJCOPY) -O binary $(OUT)/eenk-device.elf $(PLUGIN_DIR)/app.bin
	chmod 644 $(PLUGIN_DIR)/app.bin
	python3 tools/check_hub_contract.py .
	@rm -rf $(OUT)/sd/plugins/eenk
	@mkdir -p $(OUT)/sd/plugins/eenk
	cp -R $(PLUGIN_DIR)/. $(OUT)/sd/plugins/eenk/
	@ls -lh $(PLUGIN_DIR)/app.bin $(PLUGIN_DIR)/plugin.js $(PLUGIN_DIR)/manifest.json $(PLUGIN_DIR)/fonts/
	@echo "Updated $(PLUGIN_DIR)/app.bin and staged 4 MiB PSRAM plugin at $(OUT)/sd/plugins/eenk/"

test: $(OUT)/eenk.bin verify-isa runner check-hub
	bash test/run_tests.sh

screenshots: $(OUT)/eenk.bin runner
	bash tools/gen_screenshots.sh

clean:
	rm -rf $(OUT)

-include $(OBJS:.o=.d)
