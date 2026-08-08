ARCH ?= x86_64

# debug, release
BUILD_MODE ?= debug
BUILD_PLATFORM ?= linux
COMPILER_PREFIX :=
SOURCE_DATE_EPOCH ?= $(shell git log -1 --format=%ct 2>/dev/null || echo 0)

QEMU_EXTRA_ARGS ?=
QEMU_INTEGRATION_TEST ?= 0
ZERO_DEVICE_V1_REGRESSION ?= 0
QEMU_TEST_SEED ?= 1
QEMU_TEST_ITERATIONS ?= 16
QEMU_TEST_INJECT_MASK ?= 0
QEMU_TEST_PROFILE ?= active
PRODUCTION_INIT_PROFILE ?= generic
PRODUCTION_ADAPTER_INJECT_MASK ?= 0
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

ifeq ($(filter $(PRODUCTION_INIT_PROFILE),generic q35-acceptance),)
$(error Invalid PRODUCTION_INIT_PROFILE: $(PRODUCTION_INIT_PROFILE))
endif

ifeq ($(ZERO_DEVICE_V1_REGRESSION),1)
ifneq ($(QEMU_INTEGRATION_TEST),1)
$(error ZERO_DEVICE_V1_REGRESSION=1 requires QEMU_INTEGRATION_TEST=1)
endif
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

OVMF_PATH ?= ./OVMF_CODE_4M.fd

OUTPUT_DIR := output
OBJ_VARIANT := -$(TOOLCHAIN_ID)$(if $(filter 1,$(QEMU_INTEGRATION_TEST)),-qemu-integration,-production-$(PRODUCTION_INIT_PROFILE)$(if $(filter-out 0,$(PRODUCTION_ADAPTER_INJECT_MASK)),-adapter-i$(PRODUCTION_ADAPTER_INJECT_MASK),))$(if $(filter 1,$(ZERO_DEVICE_V1_REGRESSION)),-device-v1-regression,)
OBJ_DIR := $(OUTPUT_DIR)/obj/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
ESP_DIR := $(OUTPUT_DIR)/esp/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
CONFIG_STAMP := $(OBJ_DIR)/.build-config
PRODUCTION_INIT_BIN := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.bin
PRODUCTION_INIT_ELF := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.elf
PRODUCTION_INIT_START_OBJ := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.nasm.o
PRODUCTION_INIT_C_OBJ := $(OBJ_DIR)/user/init/production_init.c.o
PRODUCTION_INIT_RUNTIME_OBJ := $(OBJ_DIR)/user/runtime/runtime.c.o
DEVICE_V1_REGRESSION_RUNTIME_OBJ := \
	$(OBJ_DIR)/regression/user/device_v1_regression_runtime.c.o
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
INTEGRATION_PHASE5_SYNTHETIC_MANAGER_OBJ := \
	$(OBJ_DIR)/regression/user/synthetic_manager_v1.c.o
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
SYNTHETIC_DRIVER_V1_BIN := $(OBJ_DIR)/src/arch/$(ARCH)/bin/synthetic_driver_v1.bin
SYNTHETIC_DRIVER_V1_ELF := $(OBJ_DIR)/src/arch/$(ARCH)/bin/synthetic_driver_v1.elf
SYNTHETIC_DRIVER_V1_START_OBJ := \
	$(OBJ_DIR)/regression/src/arch/$(ARCH)/bin/synthetic_driver_v1.nasm.o
SYNTHETIC_DRIVER_V1_C_OBJ := \
	$(OBJ_DIR)/regression/user/synthetic_driver_v1.c.o
INTEGRATION_PHASE5_BIN := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_phase5_synthetic.bin
INTEGRATION_PHASE5_ELF := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_phase5_synthetic.elf
INTEGRATION_PHASE5_START_OBJ := \
	$(OBJ_DIR)/regression/src/arch/$(ARCH)/bin/ring3_phase5_synthetic.nasm.o
INTEGRATION_PHASE5_C_OBJ := \
	$(OBJ_DIR)/regression/user/integration_phase5_synthetic.c.o
RING3_SYNTHETIC_WAIT_BIN := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_synthetic_wait.bin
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

ifeq ($(QEMU_INTEGRATION_TEST),1)
CFLAGS += -DQEMU_INTEGRATION_TEST \
	-DREGISTRY_BROKER_BIN=\"$(abspath $(REGISTRY_BROKER_BIN))\" \
	-DINTEGRATION_PHASE5_BIN=\"$(abspath $(INTEGRATION_PHASE5_BIN))\"
endif

CFLAGS += -DZERO_DEVICE_V1_REGRESSION=$(ZERO_DEVICE_V1_REGRESSION)
PRODUCTION_INIT_CFLAGS += \
	-DZERO_DEVICE_V1_REGRESSION=$(ZERO_DEVICE_V1_REGRESSION)
ifeq ($(PRODUCTION_INIT_PROFILE),q35-acceptance)
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_Q35_ACCEPTANCE=1
PRODUCTION_INIT_NASM_FLAGS := -DZERO_PRODUCTION_Q35_ACCEPTANCE=1
else
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_Q35_ACCEPTANCE=0
PRODUCTION_INIT_NASM_FLAGS := -DZERO_PRODUCTION_Q35_ACCEPTANCE=0
endif
ifneq ($(PRODUCTION_ADAPTER_INJECT_MASK),0)
ifneq ($(PRODUCTION_INIT_PROFILE),q35-acceptance)
$(error PRODUCTION_ADAPTER_INJECT_MASK requires PRODUCTION_INIT_PROFILE=q35-acceptance)
endif
PRODUCTION_INIT_CFLAGS += \
	-DZERO_PRODUCTION_ADAPTER_INJECT_MASK=$(PRODUCTION_ADAPTER_INJECT_MASK)
else
PRODUCTION_INIT_CFLAGS += -DZERO_PRODUCTION_ADAPTER_INJECT_MASK=0
endif
ifeq ($(ZERO_DEVICE_V1_REGRESSION),1)
CFLAGS += -Iregression/include
PRODUCTION_INIT_CFLAGS += -Iregression/include
endif

$(shell mkdir -p $(OBJ_DIR) $(ESP_DIR)/efi/boot)

default: all

FIND_REGEX_TEMPLATE := \#\#REGEX\#\#
FIND_FLAGS := -regextype posix-extended -regex $(FIND_REGEX_TEMPLATE) -type f

define find_files
$(shell find $1 $2 $(subst $(FIND_REGEX_TEMPLATE),$3,$(FIND_FLAGS)))
endef

SERVICE_SRCS := $(call find_files,src/service, ,".*\.c$$")

include mk/device_v1_regression.mk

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
ifeq ($(ZERO_DEVICE_V1_REGRESSION),1)
C_SRCS += $(DEVICE_V1_REGRESSION_KERNEL_SRCS)
endif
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
$(OBJ_DIR)/src/arch/$(ARCH)/drv/early_serial.c.o: private CFLAGS := $(FATAL_CFLAGS)

BIN_SRCS := $(call find_files,src/arch/$(ARCH)/bin/,,".*\.nasm$$")
ifneq ($(QEMU_INTEGRATION_TEST),1)
BIN_SRCS := $(filter %/ap_boot.nasm,$(BIN_SRCS))
else
BIN_SRCS := $(filter-out %/production_init.nasm \
		%/integration/registry/ring3_registry_broker.nasm \
		%/integration/common/ring3_smoke_supervisor.nasm \
		%/ring3_phase5_synthetic.nasm %/synthetic_driver_v1.nasm,$(BIN_SRCS))
endif
BIN_OBJS := $(patsubst %.nasm,$(OBJ_DIR)/%.bin,$(BIN_SRCS))
INTEGRATION_RUNTIME_PAYLOAD_BIN :=
ifeq ($(QEMU_INTEGRATION_TEST),1)
INTEGRATION_RUNTIME_PAYLOAD_BIN := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke.bin
BIN_OBJS := $(filter-out $(INTEGRATION_RUNTIME_PAYLOAD_BIN),$(BIN_OBJS))
endif
ifeq ($(QEMU_INTEGRATION_TEST),1)
ifeq ($(ZERO_DEVICE_V1_REGRESSION),1)
BIN_OBJS += $(RING3_SYNTHETIC_WAIT_BIN)
endif
endif
ifneq ($(QEMU_INTEGRATION_TEST),1)
BIN_OBJS += $(PRODUCTION_INIT_BIN)
endif

include mk/tests.mk

$(OBJ_DIR)/zero.efi: $(OBJ_DIR)/libzero.so
	@echo "  EFI $@"
	@SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) $(OBJCOPY) \
		-j .text -j .data -j .rodata -j .production_init \
		-j .dynamic -j .rela* -j .reloc \
		--target efi-app-x86_64 --subsystem efi-app \
		--change-addresses=0x1000000 --image-base=0x1000000 $< $@
	@SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) $(OBJCOPY) --strip-all $@

$(OBJ_DIR)/libzero.so: $(BIN_OBJS) $(OBJS) src/arch/$(ARCH)/linker.ld
	@echo "  LINK $@"
	@$(CC) $(LDFLAGS) -o $@ $(OBJS)

$(CONFIG_STAMP): FORCE Makefile mk/tests.mk mk/device_v1_regression.mk
	@mkdir -p $(dir $@)
	@tmp="$@.$$$$.tmp"; printf '%s\n' \
		"CC=$(CC)" \
		"CFLAGS=$(CFLAGS)" \
		"AS_DRIVER_FLAGS=$(AS_DRIVER_FLAGS)" \
		"LDFLAGS=$(LDFLAGS)" \
		"PRODUCTION_INIT_CFLAGS=$(PRODUCTION_INIT_CFLAGS)" \
		"PRODUCTION_INIT_PROFILE=$(PRODUCTION_INIT_PROFILE)" \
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

$(OBJ_DIR)/%.bin: %.nasm
	@echo "  NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -o $@ $<

$(RING3_SYNTHETIC_WAIT_BIN): \
		regression/src/arch/$(ARCH)/bin/ring3_synthetic_wait.nasm
	@echo "  NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -o $@ $<

$(PRODUCTION_INIT_START_OBJ): src/arch/$(ARCH)/bin/production_init.nasm \
		$(CONFIG_STAMP)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) $(PRODUCTION_INIT_NASM_FLAGS) -f elf64 -o $@ $<

$(PRODUCTION_INIT_C_OBJ): user/init/production_init.c \
		include/service/experimental/serial.h \
		include/zero/experimental/device.h \
		include/zero/experimental/device_syscall.h \
		include/zero/experimental/construction.h \
		include/zero/experimental/construction_syscall.h \
		include/zero/experimental/wait.h \
		include/zero/experimental/wait_syscall.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_RUNTIME_OBJ): user/runtime/runtime.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(DEVICE_V1_REGRESSION_RUNTIME_OBJ): regression/user/device_v1_regression_runtime.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ): user/service/registry_backend.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ): user/service/registry_actor.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_CORE_OBJ): src/service/registry/registry.c \
		src/service/registry/registry_internal.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_WIRE_OBJ): src/service/registry/registry_wire.c \
		src/service/registry/registry_internal.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SUPERVISOR_OBJ): src/service/supervisor/supervisor.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ): src/service/supervisor/supervisor_runtime.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ): user/service/supervisor_backend.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_NATIVE_IMAGE_OBJ): src/service/native_image.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SPAWN_OBJ): src/service/spawn.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_DEVICE_CLAIM_SPAWN_OBJ): \
		src/service/device_claim_spawn.c \
		include/service/experimental/device_claim_spawn.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(INTEGRATION_PHASE5_SYNTHETIC_MANAGER_OBJ): regression/user/synthetic_manager_v1.c \
		regression/include/zero/device_v1/synthetic_manager.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_ELF): $(PRODUCTION_INIT_START_OBJ) $(PRODUCTION_INIT_C_OBJ) \
		$(PRODUCTION_INIT_USER_OBJS) $(USERSPACE_SERVICE_OBJS) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ $(PRODUCTION_INIT_START_OBJ) \
		$(PRODUCTION_INIT_C_OBJ) $(PRODUCTION_INIT_USER_OBJS) \
		$(USERSPACE_SERVICE_OBJS)

$(PRODUCTION_INIT_BIN): $(PRODUCTION_INIT_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@
	@python3 scripts/check-production-init.py $(PRODUCTION_INIT_ELF) $@ \
		$(PRODUCTION_INIT_PROFILE) $(PRODUCTION_ADAPTER_INJECT_MASK)

$(REGISTRY_BROKER_START_OBJ): \
		src/arch/$(ARCH)/bin/integration/registry/ring3_registry_broker.nasm \
		$(CONFIG_STAMP)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 -o $@ $<

$(REGISTRY_BROKER_C_OBJ): src/integration/user/registry_broker.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(REGISTRY_BROKER_ELF): $(REGISTRY_BROKER_START_OBJ) \
		$(REGISTRY_BROKER_C_OBJ) $(PRODUCTION_INIT_RUNTIME_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(USERSPACE_SERVICE_OBJS) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ \
		$(REGISTRY_BROKER_START_OBJ) $(REGISTRY_BROKER_C_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(USERSPACE_SERVICE_OBJS)

$(REGISTRY_BROKER_BIN): $(REGISTRY_BROKER_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@

$(RING3_SMOKE_SUPERVISOR_START_OBJ): \
		src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.nasm \
		$(CONFIG_STAMP)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 -o $@ $<

$(RING3_SMOKE_SUPERVISOR_C_OBJ): \
		src/integration/user/smoke_supervisor.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ): \
		src/integration/user/smoke_supervisor_plan.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(RING3_SMOKE_SUPERVISOR_ELF): $(RING3_SMOKE_SUPERVISOR_START_OBJ) \
		$(RING3_SMOKE_SUPERVISOR_C_OBJ) $(RING3_SMOKE_SUPERVISOR_PLAN_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ) $(PRODUCTION_INIT_SPAWN_OBJ) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ \
		$(RING3_SMOKE_SUPERVISOR_START_OBJ) \
		$(RING3_SMOKE_SUPERVISOR_C_OBJ) $(RING3_SMOKE_SUPERVISOR_PLAN_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ) $(PRODUCTION_INIT_SPAWN_OBJ)

$(RING3_SMOKE_SUPERVISOR_BIN): $(RING3_SMOKE_SUPERVISOR_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@

$(INTEGRATION_PHASE5_START_OBJ): \
		regression/src/arch/$(ARCH)/bin/ring3_phase5_synthetic.nasm \
		$(SYNTHETIC_DRIVER_V1_BIN) $(CONFIG_STAMP)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 \
		-DSYNTHETIC_DRIVER_V1_BIN=\"$(abspath $(SYNTHETIC_DRIVER_V1_BIN))\" \
		-o $@ $<

$(INTEGRATION_PHASE5_C_OBJ): regression/user/integration_phase5_synthetic.c \
		regression/include/zero/device_v1/synthetic_manager.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(INTEGRATION_PHASE5_ELF): $(INTEGRATION_PHASE5_START_OBJ) \
		$(INTEGRATION_PHASE5_C_OBJ) $(PRODUCTION_INIT_RUNTIME_OBJ) \
		$(DEVICE_V1_REGRESSION_RUNTIME_OBJ) \
		$(PRODUCTION_INIT_NATIVE_IMAGE_OBJ) $(PRODUCTION_INIT_SPAWN_OBJ) \
		$(INTEGRATION_PHASE5_SYNTHETIC_MANAGER_OBJ) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ \
		$(INTEGRATION_PHASE5_START_OBJ) $(INTEGRATION_PHASE5_C_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(DEVICE_V1_REGRESSION_RUNTIME_OBJ) \
		$(PRODUCTION_INIT_NATIVE_IMAGE_OBJ) \
		$(PRODUCTION_INIT_SPAWN_OBJ) $(INTEGRATION_PHASE5_SYNTHETIC_MANAGER_OBJ)

$(INTEGRATION_PHASE5_BIN): $(INTEGRATION_PHASE5_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@

$(SYNTHETIC_DRIVER_V1_START_OBJ): \
		regression/src/arch/$(ARCH)/bin/synthetic_driver_v1.nasm $(CONFIG_STAMP)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 -o $@ $<

$(SYNTHETIC_DRIVER_V1_C_OBJ): regression/user/synthetic_driver_v1.c \
		regression/include/zero/device_v1/synthetic_driver.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(SYNTHETIC_DRIVER_V1_ELF): $(SYNTHETIC_DRIVER_V1_START_OBJ) \
		$(SYNTHETIC_DRIVER_V1_C_OBJ) $(PRODUCTION_INIT_RUNTIME_OBJ) \
		$(DEVICE_V1_REGRESSION_RUNTIME_OBJ) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ \
		$(SYNTHETIC_DRIVER_V1_START_OBJ) $(SYNTHETIC_DRIVER_V1_C_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(DEVICE_V1_REGRESSION_RUNTIME_OBJ)

$(SYNTHETIC_DRIVER_V1_BIN): $(SYNTHETIC_DRIVER_V1_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@
	@python3 scripts/check-synthetic-driver-v1.py \
		$(SYNTHETIC_DRIVER_V1_ELF) $@

ifneq ($(QEMU_INTEGRATION_TEST),1)
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(PRODUCTION_INIT_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(PRODUCTION_INIT_BIN)
else
ifeq ($(ZERO_DEVICE_V1_REGRESSION),1)
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN) \
	$(INTEGRATION_PHASE5_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN) \
	$(INTEGRATION_PHASE5_BIN)
else
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN)
endif
$(OBJ_DIR)/src/integration/tests/common_arch.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/common_arch.c.o: $(BIN_OBJS)
$(OBJ_DIR)/src/integration/tests/device.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/device.c.o: $(BIN_OBJS)
$(OBJ_DIR)/src/integration/tests/device_regression.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/device_regression.c.o: $(BIN_OBJS)
$(OBJ_DIR)/src/integration/tests/thread.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/thread.c.o: $(BIN_OBJS)
$(OBJ_DIR)/src/integration/tests/waitset.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/waitset.c.o: $(BIN_OBJS)
endif

$(OBJ_DIR)/%.S.o: %.S $(CONFIG_STAMP)
	@echo "  AS $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) $(AS_DRIVER_FLAGS) -Wa,--MD,$@.d.tmp -o $@ $< # 这里源文件名.d是gcc生成的依赖 原文件名.o.d是gas生成的依赖
	@sed -e 's| /tmp/[^ ]*\.[sS]||g' $@.d.tmp > $@.d
	@rm $@.d.tmp

.gdbinit: FORCE
	@printf 'define zero_load_dbgsym\nadd-symbol-file %s -o $$arg0\nend\n' \
		"$(realpath $(OBJ_DIR)/libzero.so)" > .gdbinit

DEPS = $(OBJS:.o=.d)
DEPS += $(AS_OBJS:.o=.o.d)
DEPS += $(PRODUCTION_INIT_C_OBJ:.o=.d) $(PRODUCTION_INIT_USER_OBJS:.o=.d) \
	$(USERSPACE_SERVICE_OBJS:.o=.d) $(REGISTRY_BROKER_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ:.o=.d) \
	$(SYNTHETIC_DRIVER_V1_C_OBJ:.o=.d) $(INTEGRATION_PHASE5_C_OBJ:.o=.d)
-include $(DEPS)

all: $(OBJ_DIR)/zero.efi

synthetic-driver-v1:
	@$(MAKE) synthetic-driver-v1-regression ZERO_DEVICE_V1_REGRESSION=1

synthetic-driver-v1-regression: $(SYNTHETIC_DRIVER_V1_BIN)

check-synthetic-driver-v1:
	@$(MAKE) check-synthetic-driver-v1-regression ZERO_DEVICE_V1_REGRESSION=1

check-synthetic-driver-v1-regression: $(SYNTHETIC_DRIVER_V1_BIN)

clean:
	@echo "  CLEAN $(abspath $(OUTPUT_DIR)) and generated source-tree NASM binaries"
	@find $(OUTPUT_DIR) -mindepth 1 -delete 2>/dev/null || true
	@find src/arch/$(ARCH)/bin regression/src/arch/$(ARCH)/bin \
		-type f -name '*.bin' -delete

INTEGRATION_TEST_MANIFEST := $(ESP_DIR)/efi/zero/test.mf
INTEGRATION_TEST_RUNTIME_PAYLOAD := $(ESP_DIR)/efi/zero/ring3.bin
ifeq ($(QEMU_INTEGRATION_TEST),1)
$(INTEGRATION_TEST_RUNTIME_PAYLOAD): $(INTEGRATION_RUNTIME_PAYLOAD_BIN)
	@echo "  TEST-PAYLOAD $@"
	@mkdir -p $(dir $@)
	@cp "$<" "$@"

$(INTEGRATION_TEST_MANIFEST): FORCE $(INTEGRATION_TEST_RUNTIME_PAYLOAD) \
		scripts/write-integration-test-manifest.py
	@echo "  TEST-MANIFEST $@"
	@python3 scripts/write-integration-test-manifest.py "$@" \
		"$(INTEGRATION_TEST_RUNTIME_PAYLOAD)" \
		"$(QEMU_TEST_ITERATIONS)" "$(QEMU_TEST_SEED)" "$(QEMU_TEST_INJECT_MASK)" \
		"$(QEMU_TEST_PROFILE)"
copy-esp: $(INTEGRATION_TEST_RUNTIME_PAYLOAD) $(INTEGRATION_TEST_MANIFEST)
endif

copy-esp: $(OBJ_DIR)/zero.efi
	cp $(OBJ_DIR)/zero.efi $(ESP_DIR)/efi/boot/bootx64.efi

run-only: .gdbinit
	qemu-system-x86_64 -drive if=pflash,format=raw,unit=0,readonly=on,file=$(OVMF_PATH) -drive file=fat:rw:$(ESP_DIR),format=raw -machine q35 -net none -smp 4 -serial stdio -s $(QEMU_EXTRA_ARGS)

build-run: $(OBJ_DIR)/zero.efi copy-esp run-only

.PHONY: all synthetic-driver-v1 synthetic-driver-v1-regression \
	check-synthetic-driver-v1 check-synthetic-driver-v1-regression clean copy-esp \
	run-only build-run .gdbinit FORCE
