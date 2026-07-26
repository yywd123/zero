ARCH ?= x86_64

# debug, release
BUILD_MODE ?= debug
BUILD_PLATFORM ?= linux
COMPILER_PREFIX :=
SOURCE_DATE_EPOCH ?= $(shell git log -1 --format=%ct 2>/dev/null || echo 0)

QEMU_EXTRA_ARGS ?=
QEMU_INTEGRATION_TEST ?= 0
QEMU_TEST_SEED ?= 1
QEMU_TEST_ITERATIONS ?= 100
QEMU_TEST_INJECT_MASK ?= 0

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
OBJ_VARIANT := -$(TOOLCHAIN_ID)$(if $(filter 1,$(QEMU_INTEGRATION_TEST)),-qemu-integration-s$(QEMU_TEST_SEED)-n$(QEMU_TEST_ITERATIONS)-i$(QEMU_TEST_INJECT_MASK),)
OBJ_DIR := $(OUTPUT_DIR)/obj/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
ESP_DIR := $(OUTPUT_DIR)/esp/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
CONFIG_STAMP := $(OBJ_DIR)/.build-config
PRODUCTION_INIT_BIN := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.bin
PRODUCTION_INIT_ELF := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.elf
PRODUCTION_INIT_START_OBJ := $(OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.nasm.o
PRODUCTION_INIT_C_OBJ := $(OBJ_DIR)/user/production_init.c.o
PRODUCTION_INIT_RUNTIME_OBJ := $(OBJ_DIR)/user/runtime.c.o
PRODUCTION_INIT_REGISTRY_BACKEND_OBJ := $(OBJ_DIR)/user/registry_backend_v1.c.o
PRODUCTION_INIT_REGISTRY_ACTOR_OBJ := $(OBJ_DIR)/user/registry_actor_v1.c.o
PRODUCTION_INIT_REGISTRY_CORE_OBJ := $(OBJ_DIR)/user/registry_v1.c.o
PRODUCTION_INIT_REGISTRY_WIRE_OBJ := $(OBJ_DIR)/user/registry_v1_wire.c.o
PRODUCTION_INIT_SUPERVISOR_OBJ := $(OBJ_DIR)/user/supervisor_v1.c.o
PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ := \
	$(OBJ_DIR)/user/supervisor_runtime_v1.c.o
PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ := \
	$(OBJ_DIR)/user/supervisor_backend_v1.c.o
PRODUCTION_INIT_NATIVE_IMAGE_OBJ := $(OBJ_DIR)/user/native_image_v1.c.o
PRODUCTION_INIT_SPAWN_OBJ := $(OBJ_DIR)/user/spawn_v1.c.o
USERSPACE_SERVICE_OBJS := $(PRODUCTION_INIT_REGISTRY_CORE_OBJ) \
	$(PRODUCTION_INIT_REGISTRY_WIRE_OBJ) \
	$(PRODUCTION_INIT_SUPERVISOR_OBJ) \
	$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ) \
	$(PRODUCTION_INIT_NATIVE_IMAGE_OBJ) \
	$(PRODUCTION_INIT_SPAWN_OBJ)
PRODUCTION_INIT_USER_OBJS := $(PRODUCTION_INIT_RUNTIME_OBJ) \
	$(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
	$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
	$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ)
INTEGRATION_PHASE4_BIN := $(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_phase4_broker.bin
INTEGRATION_PHASE4_ELF := $(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_phase4_broker.elf
INTEGRATION_PHASE4_START_OBJ := $(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_phase4_broker.nasm.o
INTEGRATION_PHASE4_C_OBJ := $(OBJ_DIR)/user/integration_phase4.c.o

CFLAGS = -c -std=c23 -g -flto -fPIC -ffreestanding -nostdlib -fdata-sections -ffunction-sections -mno-red-zone -fno-stack-protector -fno-omit-frame-pointer -Wall -Wextra -Wformat-security -Werror -trigraphs -Iinclude -include include/base.h -MMD -MP
LDFLAGS = -flto -nostdlib -nostartfiles -shared -Wl,-Tsrc/arch/$(ARCH)/linker.ld,-Bsymbolic,-Bstatic,-gc-sections,--build-id=sha1
PRODUCTION_INIT_CFLAGS = -c -std=c23 -O2 -ffreestanding -nostdlib \
	-fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
	-fno-unwind-tables -fno-ident -fno-builtin -ffunction-sections \
	-fdata-sections -mno-red-zone -mcmodel=small -m64 -march=x86-64 \
	-Wall -Wextra -Werror -Iinclude -include include/base.h -MMD -MP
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
	-DQEMU_TEST_SEED=$(QEMU_TEST_SEED) \
	-DQEMU_TEST_ITERATIONS=$(QEMU_TEST_ITERATIONS) \
	-DQEMU_TEST_INJECT_MASK=$(QEMU_TEST_INJECT_MASK) \
	-DINTEGRATION_PHASE4_BIN=\"$(abspath $(INTEGRATION_PHASE4_BIN))\"
endif

$(shell mkdir -p $(OBJ_DIR) $(ESP_DIR)/efi/boot)

default: all

FIND_REGEX_TEMPLATE := \#\#REGEX\#\#
FIND_FLAGS := -regextype posix-extended -regex $(FIND_REGEX_TEMPLATE) -type f

define find_files
$(shell find $1 $2 $(subst $(FIND_REGEX_TEMPLATE),$3,$(FIND_FLAGS)))
endef

SERVICE_SRCS := $(call find_files,src/service, ,".*\.c$$")

C_SRCS := $(call find_files,src,! -path "src/arch/*" ! -path "src/third-party/*",".*\.c$$")
C_SRCS := $(filter-out $(SERVICE_SRCS),$(C_SRCS))
C_SRCS += $(call find_files,src/arch/$(ARCH),,".*\.c$$")
ifneq ($(QEMU_INTEGRATION_TEST),1)
C_SRCS := $(filter-out src/arch/$(ARCH)/kernel/integration_test.c,$(C_SRCS))
else
C_SRCS := $(filter-out src/kernel/production_init.c,$(C_SRCS))
endif
AS_SRCS := $(call find_files,src,! -path "src/arch/*",".*\.S$$")
AS_SRCS += $(call find_files,src/arch/$(ARCH),,".*\.S$$")
# third-party
CFLAGS += -Isrc/third-party/uacpi/include
C_SRCS += $(call find_files,src/third-party/,,".*-impl\.c$$")
C_SRCS += $(call find_files,src/third-party/uacpi/source,,".*\.c$$")

C_OBJS := $(patsubst src/%.c,$(OBJ_DIR)/src/%.c.o,$(C_SRCS))
AS_OBJS := $(patsubst src/%.S,$(OBJ_DIR)/src/%.S.o,$(AS_SRCS))
OBJS := $(C_OBJS) $(AS_OBJS)

BIN_SRCS := $(call find_files,src/arch/$(ARCH)/bin/,,".*\.nasm$$")
ifneq ($(QEMU_INTEGRATION_TEST),1)
BIN_SRCS := $(filter %/ap_boot.nasm,$(BIN_SRCS))
else
BIN_SRCS := $(filter-out %/production_init.nasm %/ring3_phase4_broker.nasm,$(BIN_SRCS))
endif
BIN_OBJS := $(patsubst src/arch/$(ARCH)/bin/%.nasm,$(OBJ_DIR)/src/arch/$(ARCH)/bin/%.bin,$(BIN_SRCS))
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

$(OBJ_DIR)/libzero.so: $(BIN_OBJS) $(OBJS)
	@echo "  LINK $@"
	@$(CC) $(LDFLAGS) -o $@ $(OBJS)

$(CONFIG_STAMP): FORCE Makefile mk/tests.mk
	@mkdir -p $(dir $@)
	@tmp="$@.$$$$.tmp"; printf '%s\n' \
		"CC=$(CC)" \
		"CFLAGS=$(CFLAGS)" \
		"AS_DRIVER_FLAGS=$(AS_DRIVER_FLAGS)" \
		"LDFLAGS=$(LDFLAGS)" \
		"PRODUCTION_INIT_CFLAGS=$(PRODUCTION_INIT_CFLAGS)" \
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

$(OBJ_DIR)/src/arch/$(ARCH)/bin/%.bin: src/arch/$(ARCH)/bin/%.nasm
	@echo "  NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -o $@ $<

$(PRODUCTION_INIT_START_OBJ): src/arch/$(ARCH)/bin/production_init.nasm $(CONFIG_STAMP)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 -o $@ $<

$(PRODUCTION_INIT_C_OBJ): user/production_init.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_RUNTIME_OBJ): user/runtime.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ): user/registry_backend_v1.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ): user/registry_actor_v1.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_CORE_OBJ): src/service/registry_v1.c \
		src/service/registry_v1_internal.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_REGISTRY_WIRE_OBJ): src/service/registry_v1_wire.c \
		src/service/registry_v1_internal.h $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SUPERVISOR_OBJ): src/service/supervisor_v1.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ): src/service/supervisor_runtime_v1.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ): user/supervisor_backend_v1.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_NATIVE_IMAGE_OBJ): src/service/native_image_v1.c \
		$(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_SPAWN_OBJ): src/service/spawn_v1.c $(CONFIG_STAMP)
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
	@python3 scripts/check-production-init.py $(PRODUCTION_INIT_ELF) $@

$(INTEGRATION_PHASE4_START_OBJ): src/arch/$(ARCH)/bin/ring3_phase4_broker.nasm \
		$(CONFIG_STAMP)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 -o $@ $<

$(INTEGRATION_PHASE4_C_OBJ): user/integration_phase4.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(INTEGRATION_PHASE4_ELF): $(INTEGRATION_PHASE4_START_OBJ) \
		$(INTEGRATION_PHASE4_C_OBJ) $(PRODUCTION_INIT_RUNTIME_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(USERSPACE_SERVICE_OBJS) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ \
		$(INTEGRATION_PHASE4_START_OBJ) $(INTEGRATION_PHASE4_C_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(USERSPACE_SERVICE_OBJS)

$(INTEGRATION_PHASE4_BIN): $(INTEGRATION_PHASE4_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@

ifneq ($(QEMU_INTEGRATION_TEST),1)
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(PRODUCTION_INIT_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(PRODUCTION_INIT_BIN)
else
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) $(INTEGRATION_PHASE4_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) $(INTEGRATION_PHASE4_BIN)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/integration_test.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/kernel/integration_test.c.o: $(BIN_OBJS)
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
	$(USERSPACE_SERVICE_OBJS:.o=.d) $(INTEGRATION_PHASE4_C_OBJ:.o=.d)
-include $(DEPS)

all: $(OBJ_DIR)/zero.efi

clean:
	@echo "  CLEAN $(abspath $(OUTPUT_DIR)) and generated source-tree NASM binaries"
	@find $(OUTPUT_DIR) -mindepth 1 -delete 2>/dev/null || true
	@rm -f src/arch/$(ARCH)/bin/*.bin

copy-esp: $(OBJ_DIR)/zero.efi
	cp $(OBJ_DIR)/zero.efi $(ESP_DIR)/efi/boot/bootx64.efi

run-only: .gdbinit
	qemu-system-x86_64 -drive if=pflash,format=raw,unit=0,readonly=on,file=$(OVMF_PATH) -hda fat:rw:$(ESP_DIR) -machine q35 -net none -smp 4 -serial stdio -s $(QEMU_EXTRA_ARGS)

build-run: $(OBJ_DIR)/zero.efi copy-esp run-only

.PHONY: all clean copy-esp run-only build-run .gdbinit FORCE
