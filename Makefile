ARCH ?= x86_64

# debug, release
BUILD_MODE ?= debug
BUILD_PLATFORM ?= linux
COMPILER_PREFIX :=
SOURCE_DATE_EPOCH ?= $(shell git log -1 --format=%ct 2>/dev/null || echo 0)

QEMU_EXTRA_ARGS ?=
# Integration runs are owned by the Scaffold runner (scaffold run <profile>):
# debug.py stages a private ESP (test.mf/ring3.bin) and integration_runner.py
# adds completion devices. QEMU_INTEGRATION_TEST=1 here is build-only, used by
# the [build.integration] profile via `make all`.
QEMU_INTEGRATION_TEST ?= 0
ifeq ($(QEMU_INTEGRATION_TEST),1)
ifneq ($(filter run-only build-run copy-esp,$(MAKECMDGOALS)),)
$(error integration runs are not part of the Make surface: use `scaffold run <profile>`; QEMU_INTEGRATION_TEST=1 is build-only for `make all`)
endif
endif
PRODUCTION_INIT_PROFILE ?= generic
PRODUCTION_ACCEPTANCE_COMPLETION ?= 0
PRODUCTION_SMOKE_INJECT_MASK ?= 0
PRODUCTION_ADAPTER_INJECT_MASK ?= 0
VTD_DENY_ALL_ACTIVATION ?= 0
SCAFFOLD_TERM_COLOR ?= auto

COLOR_ENABLED := 0
ifeq ($(SCAFFOLD_TERM_COLOR),always)
COLOR_ENABLED := 1
else ifeq ($(SCAFFOLD_TERM_COLOR),auto)
COLOR_ENABLED := $(shell test -t 1 && printf 1 || printf 0)
endif
ifeq ($(COLOR_ENABLED),1)
ifneq ($(findstring clang,$(CC)),)
DIAGNOSTIC_COLOR_CFLAGS := -fcolor-diagnostics
else
DIAGNOSTIC_COLOR_CFLAGS := -fdiagnostics-color=always
endif
endif

ifeq ($(filter $(PRODUCTION_INIT_PROFILE),generic device-acceptance),)
$(error Invalid PRODUCTION_INIT_PROFILE: $(PRODUCTION_INIT_PROFILE))
endif

GIT_DESCRIBE := $(shell git describe --tags --always --dirty 2>/dev/null || echo unknown)
BUILD_ID ?= $(if $(GIT_DESCRIBE),$(subst -,_,git_$(GIT_DESCRIBE)),unknown)

BUILD_TRIPLE := $(BUILD_PLATFORM)-$(ARCH)-$(BUILD_ID)
ifeq ($(BUILD_MODE),debug)
		BUILD_TRIPLE := $(BUILD_TRIPLE)\#debug
endif

NASM ?= nasm
CC ?= $(COMPILER_PREFIX)gcc
CXX ?= $(COMPILER_PREFIX)g++
LD ?= $(COMPILER_PREFIX)ld
AR ?= $(COMPILER_PREFIX)ar
STRIP ?= $(COMPILER_PREFIX)strip
OBJCOPY ?= $(COMPILER_PREFIX)objcopy

CC_IS_CLANG := $(findstring clang,$(shell $(CC) --version 2>/dev/null | head -1))
TOOLCHAIN_ID := $(if $(CC_IS_CLANG),clang,gcc)
AS_DRIVER_FLAGS :=
ifneq ($(CC_IS_CLANG),)
AS_DRIVER_FLAGS += -fno-integrated-as
endif

OVMF_PATH ?= ./output/scaffold-inputs/ovmf/OVMF_CODE_4M.fd

OUTPUT_DIR := output
OBJ_VARIANT := -$(TOOLCHAIN_ID)$(if $(filter 1,$(QEMU_INTEGRATION_TEST)),-qemu-integration,-production-$(PRODUCTION_INIT_PROFILE)$(if $(filter 1,$(PRODUCTION_ACCEPTANCE_COMPLETION)),-acceptance-completion,)$(if $(filter-out 0,$(PRODUCTION_SMOKE_INJECT_MASK)),-smoke-i$(PRODUCTION_SMOKE_INJECT_MASK),)$(if $(filter 1,$(VTD_DENY_ALL_ACTIVATION)),-vtd-deny-all,)$(if $(filter-out 0,$(PRODUCTION_ADAPTER_INJECT_MASK)),-adapter-i$(PRODUCTION_ADAPTER_INJECT_MASK),))
OBJ_DIR := $(OUTPUT_DIR)/obj/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
ESP_DIR := $(OUTPUT_DIR)/esp/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
CONFIG_STAMP := $(OBJ_DIR)/.build-config
PRODUCTION_INIT_BIN := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.bin
PRODUCTION_INIT_ELF := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.elf
PRODUCTION_INIT_START_OBJ := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.nasm.o
PRODUCTION_INIT_C_OBJ := $(OBJ_DIR)/user/init/production_init.c.o
PRODUCTION_INIT_RUNTIME_OBJ := $(OBJ_DIR)/user/runtime/runtime.c.o
PRODUCTION_INIT_REGISTRY_BACKEND_OBJ := \
	$(OBJ_DIR)/user/service/registry_backend.c.o
PRODUCTION_INIT_REGISTRY_ACTOR_OBJ := $(OBJ_DIR)/user/service/registry_actor.c.o
PRODUCTION_INIT_REGISTRY_CORE_OBJ := $(OBJ_DIR)/src/service/registry/registry.c.o
PRODUCTION_INIT_REGISTRY_WIRE_OBJ := $(OBJ_DIR)/src/service/registry/registry_wire.c.o
PRODUCTION_INIT_SUPERVISOR_OBJ := $(OBJ_DIR)/src/service/supervisor/supervisor.c.o
PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ := \
	$(OBJ_DIR)/src/service/supervisor/supervisor_runtime.c.o
PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ := \
	$(OBJ_DIR)/user/service/supervisor_backend.c.o
PRODUCTION_INIT_NATIVE_IMAGE_OBJ := $(OBJ_DIR)/src/service/native_image.c.o
PRODUCTION_INIT_SPAWN_OBJ := $(OBJ_DIR)/src/service/spawn.c.o
PRODUCTION_INIT_DEVICE_CLAIM_SPAWN_OBJ := \
	$(OBJ_DIR)/src/service/device_claim_spawn.c.o
USERSPACE_SERVICE_OBJS := $(PRODUCTION_INIT_REGISTRY_CORE_OBJ) \
	$(PRODUCTION_INIT_REGISTRY_WIRE_OBJ) \
	$(PRODUCTION_INIT_SUPERVISOR_OBJ) \
	$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ) \
	$(PRODUCTION_INIT_NATIVE_IMAGE_OBJ) \
	$(PRODUCTION_INIT_SPAWN_OBJ) \
	$(PRODUCTION_INIT_DEVICE_CLAIM_SPAWN_OBJ)
PRODUCTION_INIT_USER_OBJS := $(PRODUCTION_INIT_RUNTIME_OBJ) \
	$(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
	$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
	$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ)
REGISTRY_BROKER_BIN := $(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_registry_broker.bin
REGISTRY_BROKER_ELF := $(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_registry_broker.elf
REGISTRY_BROKER_START_OBJ := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_registry_broker.nasm.o
REGISTRY_BROKER_C_OBJ := $(OBJ_DIR)/src/integration/user/registry_broker.c.o
RING3_SMOKE_SUPERVISOR_BIN := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.bin
RING3_SMOKE_SUPERVISOR_ELF := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.elf
RING3_SMOKE_SUPERVISOR_START_OBJ := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.nasm.o
RING3_SMOKE_SUPERVISOR_C_OBJ := \
	$(OBJ_DIR)/src/integration/user/smoke_supervisor.c.o
RING3_SMOKE_SUPERVISOR_PLAN_OBJ := \
	$(OBJ_DIR)/src/integration/user/smoke_supervisor_plan.c.o

CFLAGS = -c -std=c23 -g -flto -fPIC -ffreestanding -nostdlib -fdata-sections -ffunction-sections -mno-red-zone -fno-stack-protector -fno-omit-frame-pointer -Wall -Wextra -Wformat-security -Werror -trigraphs -Iinclude -include include/base.h -MMD -MP $(DIAGNOSTIC_COLOR_CFLAGS)
LDFLAGS = -flto -nostdlib -nostartfiles -shared -Wl,-Tsrc/arch/$(ARCH)/linker.ld,-Bsymbolic,-Bstatic,-gc-sections,--build-id=sha1
PRODUCTION_INIT_CFLAGS = -c -std=c23 -O2 -ffreestanding -nostdlib \
	-fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
	-fno-unwind-tables -fno-ident -fno-builtin -ffunction-sections \
	-fdata-sections -mno-red-zone -mcmodel=small -m64 -march=x86-64 \
	-Wall -Wextra -Werror -Iinclude -include include/base.h -MMD -MP
PRODUCTION_INIT_CFLAGS += $(DIAGNOSTIC_COLOR_CFLAGS)
PRODUCTION_INIT_LDFLAGS = -nostdlib --gc-sections -z noexecstack \
	-T src/arch/$(ARCH)/bin/production_init.ld

ifeq ($(BUILD_MODE),debug)
CFLAGS += -DDEBUG -O0
else ifeq ($(BUILD_MODE),release)
CFLAGS += -O2
else
$(error Invalid build mode: $(BUILD_MODE))
endif

ifeq ($(ARCH),x86_64)
# The image is smaller than 2 GiB and is relocated as one unit.  PIC small
# model keeps all intra-image references RIP-relative after the higher-half
# move; large-model GOT sequences are not safely relaxed by every LTO linker.
CFLAGS += -mcmodel=small -m64 -march=x86-64
else
$(error Invalid target arch: $(ARCH))
endif

CFLAGS += -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\" -Iinclude/arch/$(ARCH)
CFLAGS += -DPRODUCTION_INIT_BIN=\"$(abspath $(PRODUCTION_INIT_BIN))\"
CFLAGS += -DZERO_BIN_OUTPUT_DIR=$(abspath $(OBJ_DIR)/src/arch/$(ARCH)/bin)

ifeq ($(PRODUCTION_ACCEPTANCE_COMPLETION),1)
CFLAGS += -DZERO_PRODUCTION_ACCEPTANCE_COMPLETION=1
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_ACCEPTANCE_COMPLETION=1
else ifeq ($(PRODUCTION_ACCEPTANCE_COMPLETION),0)
CFLAGS += -DZERO_PRODUCTION_ACCEPTANCE_COMPLETION=0
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_ACCEPTANCE_COMPLETION=0
else
$(error PRODUCTION_ACCEPTANCE_COMPLETION must be 0 or 1)
endif

ifneq ($(filter-out 0 1 2 3 4 5 6 7,$(PRODUCTION_SMOKE_INJECT_MASK)),)
$(error PRODUCTION_SMOKE_INJECT_MASK must be an integer from 0 through 7)
endif
ifneq ($(PRODUCTION_SMOKE_INJECT_MASK),0)
ifneq ($(PRODUCTION_ACCEPTANCE_COMPLETION),1)
$(error PRODUCTION_SMOKE_INJECT_MASK requires PRODUCTION_ACCEPTANCE_COMPLETION=1)
endif
endif
CFLAGS += -DZERO_PRODUCTION_SMOKE_INJECT_MASK=$(PRODUCTION_SMOKE_INJECT_MASK)
PRODUCTION_INIT_CFLAGS += \
	-DZERO_PRODUCTION_SMOKE_INJECT_MASK=$(PRODUCTION_SMOKE_INJECT_MASK)

ifeq ($(VTD_DENY_ALL_ACTIVATION),1)
CFLAGS += -DVTD_DENY_ALL_ACTIVATION
else ifneq ($(VTD_DENY_ALL_ACTIVATION),0)
$(error VTD_DENY_ALL_ACTIVATION must be 0 or 1)
endif

ifeq ($(QEMU_INTEGRATION_TEST),1)
CFLAGS += -DQEMU_INTEGRATION_TEST \
	-DREGISTRY_BROKER_BIN=\"$(abspath $(REGISTRY_BROKER_BIN))\"
endif

ifeq ($(PRODUCTION_INIT_PROFILE),device-acceptance)
CFLAGS += -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=1
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=1
PRODUCTION_INIT_NASM_FLAGS := -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=1 \
	-DZERO_PRODUCTION_SMOKE_INJECT_MASK=$(PRODUCTION_SMOKE_INJECT_MASK)
else
CFLAGS += -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=0
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=0
PRODUCTION_INIT_NASM_FLAGS := -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=0 \
	-DZERO_PRODUCTION_SMOKE_INJECT_MASK=$(PRODUCTION_SMOKE_INJECT_MASK)
endif
ifneq ($(filter 4 5 6 7,$(PRODUCTION_SMOKE_INJECT_MASK)),)
ifneq ($(PRODUCTION_INIT_PROFILE),device-acceptance)
$(error PRODUCTION_SMOKE_INJECT_MASK bit 2 requires device-acceptance profile)
endif
endif
ifneq ($(PRODUCTION_ADAPTER_INJECT_MASK),0)
ifneq ($(PRODUCTION_INIT_PROFILE),device-acceptance)
$(error PRODUCTION_ADAPTER_INJECT_MASK requires PRODUCTION_INIT_PROFILE=device-acceptance)
endif
PRODUCTION_INIT_CFLAGS += \
	-DZERO_PRODUCTION_ADAPTER_INJECT_MASK=$(PRODUCTION_ADAPTER_INJECT_MASK)
else
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_ADAPTER_INJECT_MASK=0
endif
$(shell mkdir -p $(OBJ_DIR) $(ESP_DIR)/efi/boot)

default: all

FIND_REGEX_TEMPLATE := \#\#REGEX\#\#
FIND_FLAGS := -regextype posix-extended -regex $(FIND_REGEX_TEMPLATE) -type f

define find_files
$(shell find $1 $2 $(subst $(FIND_REGEX_TEMPLATE),$3,$(FIND_FLAGS)))
endef

SERVICE_SRCS := $(call find_files,src/service, ,".*\.c$$")

CORE_PRODUCTION_SRCS := $(call find_files,src/boot, ,".*\.c$$") \
	$(call find_files,src/kernel, ,".*\.c$$") \
	$(call find_files,src/mm, ,".*\.c$$") \
	$(call find_files,src/drv, ,".*\.c$$") \
	$(call find_files,src/utils, ,".*\.c$$")
ARCH_PRODUCTION_SRCS := $(call find_files,src/arch/$(ARCH), \
	! -path "src/arch/$(ARCH)/integration/*",".*\.c$$")
INTEGRATION_COMMON_SRCS := $(call find_files,src/integration, \
	! -path "src/integration/user/*",".*\.c$$")
INTEGRATION_ARCH_SRCS := $(call find_files,src/arch/$(ARCH)/integration, ,".*\.c$$")
INTEGRATION_TEST_SRCS := $(INTEGRATION_COMMON_SRCS) $(INTEGRATION_ARCH_SRCS)
C_SRCS := $(CORE_PRODUCTION_SRCS) $(ARCH_PRODUCTION_SRCS)
ifeq ($(QEMU_INTEGRATION_TEST),1)
C_SRCS := $(filter-out src/kernel/production_init.c,$(C_SRCS))
C_SRCS += $(INTEGRATION_TEST_SRCS)
endif
AS_SRCS := $(call find_files,src,! -path "src/arch/*",".*\.S$$")
AS_SRCS += $(call find_files,src/arch/$(ARCH),,".*\.S$$")
# third-party
CFLAGS += -Isrc/third-party/uacpi/include
C_SRCS += $(call find_files,src/third-party/,,".*-impl\.c$$")
C_SRCS += $(call find_files,src/third-party/uacpi/source,,".*\.c$$")

C_OBJS := $(patsubst %.c,$(OBJ_DIR)/%.c.o,$(C_SRCS))
AS_OBJS := $(patsubst src/%.S,$(OBJ_DIR)/src/%.S.o,$(AS_SRCS))
OBJS := $(C_OBJS) $(AS_OBJS)

FATAL_CFLAGS := $(filter-out -flto,$(CFLAGS)) -mgeneral-regs-only
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/intr.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/apic.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/terminal_dump.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/fatal_capture.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/boot_nonce.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/drv/early_serial.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/kernel/debug/panic.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/kernel/debug/log.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/kernel/debug/diagnostic_record.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/kernel/debug/formatted_message_record.c.o: private CFLAGS := $(FATAL_CFLAGS)

BIN_SRCS := $(call find_files,src/arch/$(ARCH)/bin/,,".*\.nasm$$")
ifneq ($(QEMU_INTEGRATION_TEST),1)
BIN_SRCS := $(filter %/ap_boot.nasm,$(BIN_SRCS))
else
BIN_SRCS := $(filter-out %/production_init.nasm \
		%/integration/registry/ring3_registry_broker.nasm \
		%/integration/common/ring3_smoke_supervisor.nasm,$(BIN_SRCS))
endif
BIN_OBJS := $(patsubst %.nasm,$(OBJ_DIR)/%.bin,$(BIN_SRCS))
INTEGRATION_RUNTIME_PAYLOAD_BIN :=
ifeq ($(QEMU_INTEGRATION_TEST),1)
INTEGRATION_RUNTIME_PAYLOAD_BIN := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke.bin
BIN_OBJS := $(filter-out $(INTEGRATION_RUNTIME_PAYLOAD_BIN),$(BIN_OBJS))
endif
ifneq ($(QEMU_INTEGRATION_TEST),1)
BIN_OBJS += $(PRODUCTION_INIT_BIN)
endif

UNITTEST_SRCS := $(call find_files,unittests,,".*\.c$$")
UNITTEST_SRCS += src/integration/manifest.c
UNITTEST_SRCS += src/integration/user/smoke_supervisor_plan.c
UNITTEST_CFLAGS := -std=c23 -g -Wall -Wextra -Werror -pthread
UNITTEST_CFLAGS += -DZERO_HOST_TEST -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\"
UNITTEST_CFLAGS += -Iinclude -Iinclude/arch/$(ARCH) -include include/base.h
UNITTEST_CFLAGS += -Isrc/third-party/uacpi/include
HOST_TEST_OBJ_DIR := $(OBJ_DIR)/host-test
HOST_TEST_C_SRCS := $(sort $(C_SRCS) $(SERVICE_SRCS))
HOST_TEST_C_OBJS := $(patsubst %.c,$(HOST_TEST_OBJ_DIR)/%.c.o,\
	$(HOST_TEST_C_SRCS))
HOST_TEST_AS_OBJS := $(patsubst src/%.S,$(HOST_TEST_OBJ_DIR)/src/%.S.o,$(AS_SRCS))
HOST_TEST_OBJS := $(HOST_TEST_C_OBJS) $(HOST_TEST_AS_OBJS)
HOST_TEST_DEPS := $(HOST_TEST_C_OBJS:.o=.d) $(HOST_TEST_AS_OBJS:.o=.o.d)
HOST_TEST_LIB := $(OBJ_DIR)/libzero-host-test.so
UNITTEST_LDFLAGS := -L$(OBJ_DIR) -lzero-host-test -Wl,-z,origin,-rpath,'$$ORIGIN'

include mk/hosttest.mk

$(OBJ_DIR)/zero.efi: $(OBJ_DIR)/libzero.so
	@echo "  EFI $@"
	@SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) $(OBJCOPY) \
		-j .text -j .data -j .rodata -j .note.gnu.build-id -j .production_init \
		-j .dynamic -j .rela* -j .reloc \
		--target efi-app-x86_64 --subsystem efi-app \
		--change-addresses=0x1000000 --image-base=0x1000000 $< $@
	@SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) $(OBJCOPY) --strip-all $@

$(OBJ_DIR)/libzero.so: $(BIN_OBJS) $(OBJS) src/arch/$(ARCH)/linker.ld
	@echo "  LINK $@"
	@$(CC) $(LDFLAGS) -o $@ $(OBJS)

$(CONFIG_STAMP): FORCE Makefile
	@mkdir -p $(dir $@)
	@tmp="$@.$$$$.tmp"; printf '%s\n' \
		"CC=$(CC)" \
		"CFLAGS=$(CFLAGS)" \
		"AS_DRIVER_FLAGS=$(AS_DRIVER_FLAGS)" \
		"LDFLAGS=$(LDFLAGS)" \
		"PRODUCTION_INIT_CFLAGS=$(PRODUCTION_INIT_CFLAGS)" \
		"PRODUCTION_INIT_PROFILE=$(PRODUCTION_INIT_PROFILE)" \
		"PRODUCTION_ACCEPTANCE_COMPLETION=$(PRODUCTION_ACCEPTANCE_COMPLETION)" \
		"PRODUCTION_SMOKE_INJECT_MASK=$(PRODUCTION_SMOKE_INJECT_MASK)" \
		"VTD_DENY_ALL_ACTIVATION=$(VTD_DENY_ALL_ACTIVATION)" \
		"PRODUCTION_INIT_LDFLAGS=$(PRODUCTION_INIT_LDFLAGS)" \
		"BUILD_TRIPLE=$(BUILD_TRIPLE)" \
		"KERNEL_C_SRCS=$(C_SRCS)" \
		"UNITTEST_CFLAGS=$(UNITTEST_CFLAGS)" \
		"UNITTEST_LDFLAGS=$(UNITTEST_LDFLAGS)" > "$$tmp"; \
	cmp -s "$$tmp" "$@" || mv "$$tmp" "$@"; \
	rm -f "$$tmp"

$(OBJ_DIR)/%.c.o: %.c $(CONFIG_STAMP)
	@echo "  CC $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -o $@ $<

# NASM 侧的系统调用编号由实验区域头文件生成，nasm 文件只 %include 它，不再各自
# 手工维护第二份编号副本。派生产物写在 output 树，不进入源码树；编号的唯一 owner
# 仍是 include/zero/experimental/ 下的契约头文件。
NASM_SYSCALL_INC := $(OUTPUT_DIR)/generated/zero_syscall_numbers.inc
NASM_SYSCALL_INC_SOURCES := $(wildcard include/zero/experimental/*.h) \
	include/zero/abi.h tools/dev/gen_nasm_syscall_inc.py

$(NASM_SYSCALL_INC): $(NASM_SYSCALL_INC_SOURCES)
	@mkdir -p $(dir $@)
	@python3 tools/dev/gen_nasm_syscall_inc.py -o $@

$(OBJ_DIR)/%.bin: %.nasm $(NASM_SYSCALL_INC)
	@echo "  NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -I $(dir $(NASM_SYSCALL_INC)) -o $@ $<

include mk/userspace.mk

ifneq ($(QEMU_INTEGRATION_TEST),1)
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(PRODUCTION_INIT_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(PRODUCTION_INIT_BIN)
else
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN)
$(OBJ_DIR)/src/integration/tests/common_arch.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/common_arch.c.o: $(BIN_OBJS)
$(OBJ_DIR)/src/integration/tests/device.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/device.c.o: $(BIN_OBJS)
$(OBJ_DIR)/src/integration/tests/thread.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/thread.c.o: $(BIN_OBJS)
$(OBJ_DIR)/src/integration/tests/waitset.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/waitset.c.o: $(BIN_OBJS)
endif

$(OBJ_DIR)/%.S.o: %.S $(CONFIG_STAMP)
	@echo "  AS $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) $(AS_DRIVER_FLAGS) -Wa,--MD,$@.d.tmp -o $@ $< # 这里源文件名.d是gcc生成的依赖 原文件名.o.d是gas生成的依赖
	@sed -e 's| /tmp/[^ ]*\.[sS]||g' -e '1s|:|: $< |' $@.d.tmp > $@.d
	@rm $@.d.tmp

DEPS = $(OBJS:.o=.d)
DEPS += $(AS_OBJS:.o=.o.d)
DEPS += $(PRODUCTION_INIT_C_OBJ:.o=.d) $(PRODUCTION_INIT_USER_OBJS:.o=.d) \
	$(USERSPACE_SERVICE_OBJS:.o=.d) $(REGISTRY_BROKER_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ:.o=.d)
SCAFFOLD_BUILD_SOURCE_INPUTS := $(C_SRCS) $(AS_SRCS) $(BIN_SRCS) \
	Makefile mk/hosttest.mk mk/userspace.mk scaffold.toml tools/scaffold/build.py \
	tools/scaffold/common.py tools/scaffold/config.py \
	tools/scaffold/artifact_validation.py tools/scaffold/license_compliance.py \
	src/arch/$(ARCH)/linker.ld
SCAFFOLD_BUILD_DEPENDENCY_RECORDS := \
	$(foreach source,$(C_SRCS),$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d) \
	$(foreach source,$(AS_SRCS),$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).o.d)
ifeq ($(QEMU_INTEGRATION_TEST),1)
SCAFFOLD_BUILD_SOURCE_INPUTS += \
	src/arch/$(ARCH)/bin/integration/registry/ring3_registry_broker.nasm \
	src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.nasm \
	src/integration/user/registry_broker.c \
	src/integration/user/smoke_supervisor.c \
	src/integration/user/smoke_supervisor_plan.c \
	user/runtime/runtime.c user/service/registry_backend.c \
	user/service/registry_actor.c user/service/supervisor_backend.c \
	$(patsubst $(OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)) \
	src/arch/$(ARCH)/bin/production_init.ld
SCAFFOLD_BUILD_DEPENDENCY_RECORDS += \
	$(REGISTRY_BROKER_C_OBJ)|src/integration/user/registry_broker.c|$(REGISTRY_BROKER_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_C_OBJ)|src/integration/user/smoke_supervisor.c|$(RING3_SMOKE_SUPERVISOR_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ)|src/integration/user/smoke_supervisor_plan.c|$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ:.o=.d) \
	$(foreach source,user/runtime/runtime.c user/service/registry_backend.c user/service/registry_actor.c user/service/supervisor_backend.c,$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d) \
	$(foreach source,$(patsubst $(OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)),$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d)
else
SCAFFOLD_BUILD_SOURCE_INPUTS += src/arch/$(ARCH)/bin/production_init.nasm \
	user/init/production_init.c user/runtime/runtime.c \
	user/service/registry_backend.c user/service/registry_actor.c \
	user/service/supervisor_backend.c \
	$(patsubst $(OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)) \
	src/arch/$(ARCH)/bin/production_init.ld scripts/check-production-init.py
SCAFFOLD_BUILD_DEPENDENCY_RECORDS += \
	$(foreach source,user/init/production_init.c user/runtime/runtime.c user/service/registry_backend.c user/service/registry_actor.c user/service/supervisor_backend.c,$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d) \
	$(foreach source,$(patsubst $(OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)),$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d)
endif
-include $(DEPS)

all: $(OBJ_DIR)/zero.efi

# 生成 compile_commands.json（供 clang AST / 静态分析使用）。
# 只依赖 make 与 python3，不需要 intercept-build —— 它的名字在各发行版不统一
# （Ubuntu 只在 /usr/bin 暴露带版本后缀的 intercept-build-20）。
compile-db:
	@python3 tools/dev/compile_db.py -o compile_commands.json

clean:
	@echo "  CLEAN $(abspath $(OUTPUT_DIR)) and generated source-tree NASM binaries"
	@find $(OUTPUT_DIR) -mindepth 1 -delete 2>/dev/null || true
	@find src/arch/$(ARCH)/bin -type f -name '*.bin' -delete

copy-esp: $(OBJ_DIR)/zero.efi
	cp $(OBJ_DIR)/zero.efi $(ESP_DIR)/efi/boot/bootx64.efi

run-only:
	qemu-system-x86_64 -drive if=pflash,format=raw,unit=0,readonly=on,file=$(OVMF_PATH) -drive file=fat:rw:$(ESP_DIR),format=raw -machine q35 -smp 4 $(QEMU_EXTRA_ARGS)

build-run: $(OBJ_DIR)/zero.efi copy-esp run-only

.PHONY: all compile-db clean copy-esp run-unittest $(OBJ_DIR)/unittest \
	run-only build-run FORCE
