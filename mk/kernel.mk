# Kernel 构建指令 owner；共同工具与平台机制参数在此定义。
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
ROOT_FIXTURE_EXIT_AFTER_READY ?= 0
PRODUCTION_SMOKE_INJECT_MASK ?= 0
PRODUCTION_ADAPTER_INJECT_MASK ?= 0
VTD_DENY_ALL_ACTIVATION ?= 0
ROOT_TEMPLATE ?= 0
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
EXTERNAL_ROOT := $(if $(filter 1,$(VTD_DENY_ALL_ACTIVATION)),$(if $(filter 1,$(QEMU_INTEGRATION_TEST)),0,1),0)
OBJ_VARIANT := -$(TOOLCHAIN_ID)$(if $(filter 1,$(QEMU_INTEGRATION_TEST)),-qemu-integration,-production-$(PRODUCTION_INIT_PROFILE)$(if $(filter 1,$(ROOT_FIXTURE_EXIT_AFTER_READY)),-acceptance-completion,)$(if $(filter-out 0,$(PRODUCTION_SMOKE_INJECT_MASK)),-smoke-i$(PRODUCTION_SMOKE_INJECT_MASK),)$(if $(filter 1,$(VTD_DENY_ALL_ACTIVATION)),-vtd-deny-all,)$(if $(filter-out 0,$(PRODUCTION_ADAPTER_INJECT_MASK)),-adapter-i$(PRODUCTION_ADAPTER_INJECT_MASK),)$(if $(filter 1,$(ROOT_TEMPLATE)),-root-template,))
BUNDLE_OBJ_DIR := $(OUTPUT_DIR)/bundle/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
ifneq ($(EXTERNAL_ROOT),1)
BUNDLE_OBJ_DIR = $(OBJ_DIR)
endif
# Kernel 只消费自己实际使用的故障注入低两位（root launcher 的 terminal personality）；
# 其余注入位属于 external bundle 的 userspace 配置，不进入 Kernel config/identity。
KERNEL_SMOKE_MASK := $(if $(filter 0 4,$(PRODUCTION_SMOKE_INJECT_MASK)),0,$(if $(filter 1 5,$(PRODUCTION_SMOKE_INJECT_MASK)),1,$(if $(filter 2 6,$(PRODUCTION_SMOKE_INJECT_MASK)),2,3)))
ifeq ($(EXTERNAL_ROOT),1)
# 只有Kernel机制故障注入低两位进入配置；root是否退出属于bundle内容。
OBJ_VARIANT := -$(TOOLCHAIN_ID)-production-generic$(if $(filter-out 0,$(KERNEL_SMOKE_MASK)),-smoke-i$(KERNEL_SMOKE_MASK),)-vtd-deny-all
BUILD_TRIPLE := $(BUILD_PLATFORM)-$(ARCH)-kernel$(if $(filter debug,$(BUILD_MODE)),\#debug,)
endif
OBJ_DIR := $(OUTPUT_DIR)/obj/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
ESP_DIR := $(OUTPUT_DIR)/esp/$(BUILD_MODE)/$(ARCH)$(OBJ_VARIANT)
CONFIG_STAMP := $(OBJ_DIR)/.build-config
BUNDLE_CONFIG_STAMP := $(BUNDLE_OBJ_DIR)/.bundle-config
include mk/bundle-config.mk
REGISTRY_BROKER_BIN := $(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_registry_broker.bin
REGISTRY_BROKER_ELF := $(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_registry_broker.elf
REGISTRY_BROKER_START_OBJ := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/ring3_registry_broker.nasm.o
REGISTRY_BROKER_C_OBJ := $(BUNDLE_OBJ_DIR)/user/integration/registry_broker.c.o
RING3_SMOKE_SUPERVISOR_BIN := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.bin
RING3_SMOKE_SUPERVISOR_ELF := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.elf
RING3_SMOKE_SUPERVISOR_START_OBJ := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.nasm.o
RING3_SMOKE_SUPERVISOR_C_OBJ := \
	$(BUNDLE_OBJ_DIR)/user/integration/smoke_supervisor.c.o
RING3_SMOKE_SUPERVISOR_PLAN_OBJ := \
	$(BUNDLE_OBJ_DIR)/user/integration/smoke_supervisor_plan.c.o

CFLAGS = -c -std=c23 -g -flto -fPIC -ffreestanding -nostdlib -fdata-sections -ffunction-sections -mno-red-zone -fno-stack-protector -fno-omit-frame-pointer -Wall -Wextra -Wformat-security -Werror -trigraphs -Iinclude -include include/base.h -MMD -MP $(DIAGNOSTIC_COLOR_CFLAGS)
LDFLAGS = -flto -nostdlib -nostartfiles -shared -Wl,-Tsrc/arch/$(ARCH)/linker.ld,-Bsymbolic,-Bstatic,-gc-sections,--build-id=sha1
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
# Kernel C 不再消费 $(OBJ_DIR) 下的生成头（原 generated/root_image_layout.h 随 embedded
# root 链一并删除）。NASM 的 syscall 编号走自己的 -I（见 NASM_SYSCALL_INC 规则），
# 不复用这条 seam；需要新的生成头时必须走 generation owner 决定，而不是恢复宽 include。
CFLAGS += -DZERO_BIN_OUTPUT_DIR=$(abspath $(OBJ_DIR)/src/arch/$(ARCH)/bin)

ifeq ($(ROOT_FIXTURE_EXIT_AFTER_READY),1)
else ifeq ($(ROOT_FIXTURE_EXIT_AFTER_READY),0)
else
$(error ROOT_FIXTURE_EXIT_AFTER_READY must be 0 or 1)
endif

ifneq ($(filter-out 0 1 2 3 4 5 6 7,$(PRODUCTION_SMOKE_INJECT_MASK)),)
$(error PRODUCTION_SMOKE_INJECT_MASK must be an integer from 0 through 7)
endif
ifneq ($(PRODUCTION_SMOKE_INJECT_MASK),0)
ifneq ($(ROOT_FIXTURE_EXIT_AFTER_READY),1)
$(error PRODUCTION_SMOKE_INJECT_MASK requires ROOT_FIXTURE_EXIT_AFTER_READY=1)
endif
endif
CFLAGS += -DZERO_PRODUCTION_SMOKE_INJECT_MASK=$(KERNEL_SMOKE_MASK)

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
CFLAGS += -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=$(if $(filter 1,$(EXTERNAL_ROOT)),0,1)
else
CFLAGS += -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=0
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
endif
$(shell mkdir -p $(OBJ_DIR) $(ESP_DIR)/efi/boot)

default: all

FIND_REGEX_TEMPLATE := \#\#REGEX\#\#
FIND_FLAGS := -regextype posix-extended -regex $(FIND_REGEX_TEMPLATE) -type f

define find_files
$(sort $(shell find $1 $2 $(subst $(FIND_REGEX_TEMPLATE),$3,$(FIND_FLAGS))))
endef

# 服务层分两半，而且这条边界**由路径表达**（不是靠 filter-out 维持）：
#   - user/service/core/**  纯逻辑、不碰 syscall → 进 host unittest 库
#                           （HOST_TEST_C_SRCS）供 unittests/ 链接
#   - user/service/*.c      三个 glue 文件（registry_actor / registry_backend /
#                           supervisor_backend）直接调 zero_syscall6 / zero_memory_map 等，
#                           host 上没有实现，只在 target 上跑，并由
#                           tools/scaffold/host_tests.py 配 hosttests/ 里的假 syscall 单独测试
SERVICE_SRCS := $(call find_files,user/service/core, ,".*\.c$$")

CORE_PRODUCTION_SRCS := $(call find_files,src/boot, ,".*\.c$$") \
	$(call find_files,src/kernel, ,".*\.c$$") \
	$(call find_files,src/mm, ,".*\.c$$") \
	$(call find_files,src/drv, ,".*\.c$$") \
	$(call find_files,src/utils, ,".*\.c$$")
ARCH_PRODUCTION_SRCS := $(call find_files,src/arch/$(ARCH), \
	! -path "src/arch/$(ARCH)/integration/*",".*\.c$$")
INTEGRATION_COMMON_SRCS := $(call find_files,src/integration,,".*\.c$$")
INTEGRATION_ARCH_SRCS := $(call find_files,src/arch/$(ARCH)/integration, ,".*\.c$$")
INTEGRATION_TEST_SRCS := $(INTEGRATION_COMMON_SRCS) $(INTEGRATION_ARCH_SRCS)
C_SRCS := $(CORE_PRODUCTION_SRCS) $(ARCH_PRODUCTION_SRCS)
ifeq ($(QEMU_INTEGRATION_TEST),1)
C_SRCS += $(INTEGRATION_TEST_SRCS)
endif
AS_SRCS := $(call find_files,src,! -path "src/arch/*",".*\.S$$")
AS_SRCS += $(call find_files,src/arch/$(ARCH),,".*\.S$$")
# third-party
C_SRCS += $(call find_files,src/third-party/,,".*-impl\\.c$$")

C_OBJS := $(patsubst %.c,$(OBJ_DIR)/%.c.o,$(C_SRCS))
AS_OBJS := $(patsubst src/%.S,$(OBJ_DIR)/src/%.S.o,$(AS_SRCS))
OBJS := $(C_OBJS) $(AS_OBJS)

FATAL_CFLAGS := $(filter-out -flto,$(CFLAGS)) -mgeneral-regs-only
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/intr.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/apic.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/terminal_dump.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/fatal_capture.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/kernel/boot_nonce.c.o: private CFLAGS := $(FATAL_CFLAGS)
$(OBJ_DIR)/src/arch/$(ARCH)/drv/emergency_serial.c.o: private CFLAGS := $(FATAL_CFLAGS)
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
		%/integration/common/ring3_smoke_supervisor.nasm \
		$(MEMBER_NASM_SRCS) \
		%/root_template.nasm,$(BIN_SRCS))
endif
BIN_OBJS := $(patsubst %.nasm,$(OBJ_DIR)/%.bin,$(BIN_SRCS))
INTEGRATION_RUNTIME_PAYLOAD_BIN :=
ifeq ($(QEMU_INTEGRATION_TEST),1)
INTEGRATION_RUNTIME_PAYLOAD_BIN := \
	$(OBJ_DIR)/src/arch/$(ARCH)/bin/integration/common/ring3_smoke.bin
BIN_OBJS := $(filter-out $(INTEGRATION_RUNTIME_PAYLOAD_BIN),$(BIN_OBJS))
endif

UNITTEST_SRCS := $(call find_files,unittests,,".*\.c$$")
UNITTEST_SRCS += src/integration/manifest.c
UNITTEST_SRCS += user/integration/smoke_supervisor_plan.c
UNITTEST_CFLAGS := -std=c23 -g -Wall -Wextra -Werror -pthread
UNITTEST_CFLAGS += -DZERO_HOST_TEST -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\"
UNITTEST_CFLAGS += -Iinclude -Iinclude/arch/$(ARCH) -include include/base.h
HOST_TEST_OBJ_DIR := $(OBJ_DIR)/host-test
HOST_TEST_C_SRCS := $(sort $(C_SRCS) $(SERVICE_SRCS))
HOST_TEST_C_OBJS := $(patsubst %.c,$(HOST_TEST_OBJ_DIR)/%.c.o,\
	$(HOST_TEST_C_SRCS))
HOST_TEST_AS_OBJS := $(patsubst src/%.S,$(HOST_TEST_OBJ_DIR)/src/%.S.o,$(AS_SRCS))
HOST_TEST_OBJS := $(HOST_TEST_C_OBJS) $(HOST_TEST_AS_OBJS)
HOST_TEST_DEPS := $(HOST_TEST_C_OBJS:.o=.d) $(HOST_TEST_AS_OBJS:.o=.d)
HOST_TEST_LIB := $(OBJ_DIR)/libzero-host-test.so
UNITTEST_LDFLAGS := -L$(OBJ_DIR) -lzero-host-test -Wl,-z,origin,-rpath,'$$ORIGIN'

include mk/hosttest.mk

$(OBJ_DIR)/zero.efi: $(OBJ_DIR)/libzero.so
	@echo "  EFI $@"
	@SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) $(OBJCOPY) \
		-j .text -j .data -j .rodata -j .note.gnu.build-id \
		-j .dynamic -j .rela* -j .reloc \
		--target efi-app-x86_64 --subsystem efi-app \
		--change-addresses=0x1000000 --image-base=0x1000000 $< $@
	@SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) $(OBJCOPY) --strip-all $@

$(OBJ_DIR)/libzero.so: $(BIN_OBJS) $(OBJS) src/arch/$(ARCH)/linker.ld
	@echo "  LINK $@"
	@# -z,defs：内核自重定位只处理 DT_RELA，不管 DT_JMPREL。出现未定义符号时链接器会
	@# 生成 PLT，GOT 槽停在 PLT+6，运行期跳到低地址 NX 页（DEV-009）。宁可链接期报错。
	@$(CC) $(LDFLAGS) -Wl,-z,defs -o $@ $(OBJS)

$(CONFIG_STAMP): FORCE
	@mkdir -p $(dir $@)
	@tmp="$@.$$$$.tmp"; printf '%s\n' \
		"KERNEL_INSTRUCTIONS=$$(sha256sum Makefile mk/kernel.mk)" \
		"CC=$(CC)" \
		"CFLAGS=$(CFLAGS)" \
		"AS_DRIVER_FLAGS=$(AS_DRIVER_FLAGS)" \
		"LDFLAGS=$(LDFLAGS)" \
		"VTD_DENY_ALL_ACTIVATION=$(VTD_DENY_ALL_ACTIVATION)" \
		"BUILD_TRIPLE=$(BUILD_TRIPLE)" \
		"KERNEL_C_SRCS=$(C_SRCS)" \
		"UNITTEST_CFLAGS=$(UNITTEST_CFLAGS)" \
		"UNITTEST_LDFLAGS=$(UNITTEST_LDFLAGS)" > "$$tmp"; \
	cmp -s "$$tmp" "$@" || mv "$$tmp" "$@"; \
	rm -f "$$tmp"

$(OBJ_DIR)/%.c.o: %.c $(CONFIG_STAMP)
	@echo "  CC $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -frandom-seed=$< -o $@ $<

# NASM 侧的系统调用编号由实验区域头文件生成，nasm 文件只 %include 它，不再各自
# 手工维护第二份编号副本。派生产物写在 output 树，不进入源码树；编号的唯一 owner
# 仍是 include/zero/experimental/ 下的契约头文件。
NASM_SYSCALL_INC := $(OUTPUT_DIR)/generated/zero_syscall_numbers.inc
NASM_SYSCALL_INC_SOURCES := $(wildcard include/zero/experimental/*.h) \
	include/zero/abi.h tools/dev/gen_nasm_syscall_inc.py

$(NASM_SYSCALL_INC): $(NASM_SYSCALL_INC_SOURCES)
	@mkdir -p $(dir $@)
	@python3 tools/dev/gen_nasm_syscall_inc.py -o $@

$(OBJ_DIR)/%.bin: %.nasm $(NASM_SYSCALL_INC) $(CONFIG_STAMP)
	@echo "  NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -I $(dir $(NASM_SYSCALL_INC)) -MD $@.d -MT $@ -o $@ $<

include mk/userspace.mk

ifneq ($(QEMU_INTEGRATION_TEST),1)
# container.S 只嵌入 Kernel-owned AP trampoline（BIN_OBJS）；root 映像不再进入
# Kernel artifact（外部描述生产者交付，Kernel 独立校验 sealed source）。
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS)
else
$(OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN)
$(HOST_TEST_OBJ_DIR)/src/arch/$(ARCH)/bin/container.S.o: $(BIN_OBJS) \
	$(REGISTRY_BROKER_BIN) $(RING3_SMOKE_SUPERVISOR_BIN)
$(OBJ_DIR)/src/integration/tests/common_arch.c.o: $(BIN_OBJS)
$(HOST_TEST_OBJ_DIR)/src/integration/tests/common_arch.c.o: $(BIN_OBJS)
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
DEPS += $(BIN_OBJS:%=%.d)
DEPS += $(PRODUCTION_INIT_C_OBJ:.o=.d) $(PRODUCTION_INIT_USER_OBJS:.o=.d) \
	$(USERSPACE_SERVICE_OBJS:.o=.d) $(REGISTRY_BROKER_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ:.o=.d)
SCAFFOLD_BUILD_SOURCE_INPUTS := $(C_SRCS) $(AS_SRCS) $(BIN_SRCS) \
	src/arch/$(ARCH)/bin/production_init.nasm $(MEMBER_NASM_SRCS) $(MEMBER_INCS) \
	Makefile mk/kernel.mk mk/bundle-config.mk mk/hosttest.mk mk/userspace.mk scaffold.toml tools/scaffold/build.py \
	tools/scaffold/common.py tools/scaffold/config.py \
	tools/scaffold/artifact_validation.py tools/scaffold/license_compliance.py \
	src/arch/$(ARCH)/linker.ld
SCAFFOLD_BUILD_DEPENDENCY_RECORDS := \
	$(foreach source,$(C_SRCS),$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d) \
	$(foreach source,$(AS_SRCS),$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d $(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).o.d)
KERNEL_SOURCE_INPUTS := $(C_SRCS) $(AS_SRCS) $(BIN_SRCS) src/arch/$(ARCH)/linker.ld Makefile mk/kernel.mk scripts/kernel-closure.py tools/scaffold/license_compliance.py tools/scaffold/common.py scripts/check-efi-reproducible.sh
KERNEL_DEPENDENCY_RECORDS := $(SCAFFOLD_BUILD_DEPENDENCY_RECORDS)
KERNEL_DEPENDENCY_RECORDS += $(foreach source,$(BIN_SRCS),$(patsubst %.nasm,$(OBJ_DIR)/%.bin,$(source))|$(source)|$(patsubst %.nasm,$(OBJ_DIR)/%.bin.d,$(source)))
ifeq ($(QEMU_INTEGRATION_TEST),1)
SCAFFOLD_BUILD_SOURCE_INPUTS += \
	src/arch/$(ARCH)/bin/integration/registry/ring3_registry_broker.nasm \
	src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.nasm \
	user/integration/registry_broker.c \
	user/integration/smoke_supervisor.c \
	user/integration/smoke_supervisor_plan.c \
	user/runtime/runtime.c user/service/registry_backend.c \
	user/service/registry_actor.c user/service/supervisor_backend.c \
	$(patsubst $(BUNDLE_OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)) \
	src/arch/$(ARCH)/bin/production_init.ld
SCAFFOLD_BUILD_DEPENDENCY_RECORDS += \
	$(REGISTRY_BROKER_C_OBJ)|user/integration/registry_broker.c|$(REGISTRY_BROKER_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_C_OBJ)|user/integration/smoke_supervisor.c|$(RING3_SMOKE_SUPERVISOR_C_OBJ:.o=.d) \
	$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ)|user/integration/smoke_supervisor_plan.c|$(RING3_SMOKE_SUPERVISOR_PLAN_OBJ:.o=.d) \
	$(foreach source,user/runtime/runtime.c user/service/registry_backend.c user/service/registry_actor.c user/service/supervisor_backend.c,$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d) \
	$(foreach source,$(patsubst $(BUNDLE_OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)),$(OBJ_DIR)/$(source).o|$(source)|$(OBJ_DIR)/$(source).d)
else ifeq ($(ROOT_TEMPLATE),1)
# 模板 root 的 source/dependency 集合只有它自己那几个文件；production init 不参与本构建，
# 若把它列进 input，closure 会找不到从未生成的对象。
SCAFFOLD_BUILD_SOURCE_INPUTS += src/arch/$(ARCH)/bin/root_template.nasm \
	user/root_template/root_template.c user/runtime/runtime.c \
	src/arch/$(ARCH)/bin/production_init.ld
SCAFFOLD_BUILD_DEPENDENCY_RECORDS += \
	$(foreach source,user/root_template/root_template.c user/runtime/runtime.c,$(BUNDLE_OBJ_DIR)/$(source).o|$(source)|$(BUNDLE_OBJ_DIR)/$(source).d)
else
SCAFFOLD_BUILD_SOURCE_INPUTS += src/arch/$(ARCH)/bin/production_init.nasm \
	user/init/production_init.c user/runtime/runtime.c \
	user/service/registry_backend.c user/service/registry_actor.c \
	user/service/supervisor_backend.c \
	$(patsubst $(BUNDLE_OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)) \
	src/arch/$(ARCH)/bin/production_init.ld scripts/check-production-init.py
SCAFFOLD_BUILD_DEPENDENCY_RECORDS += \
	$(foreach source,user/init/production_init.c user/runtime/runtime.c user/service/registry_backend.c user/service/registry_actor.c user/service/supervisor_backend.c,$(BUNDLE_OBJ_DIR)/$(source).o|$(source)|$(BUNDLE_OBJ_DIR)/$(source).d) \
	$(foreach source,$(patsubst $(BUNDLE_OBJ_DIR)/%.c.o,%.c,$(USERSPACE_SERVICE_OBJS)),$(BUNDLE_OBJ_DIR)/$(source).o|$(source)|$(BUNDLE_OBJ_DIR)/$(source).d)
endif
-include $(DEPS)

all: $(OBJ_DIR)/zero.efi

kernel-closure: $(OBJ_DIR)/zero.efi
	@python3 scripts/kernel-closure.py --output $(OBJ_DIR)/kernel-closure.json \
		--config $(CONFIG_STAMP) --elf $(OBJ_DIR)/libzero.so --efi $(OBJ_DIR)/zero.efi --sources $(KERNEL_SOURCE_INPUTS) \
		--records $(foreach r,$(KERNEL_DEPENDENCY_RECORDS),'$(r)') \
		--link-inputs $(OBJS) $(BIN_OBJS) src/arch/$(ARCH)/linker.ld \
		--tools $(CC) $(LD) $(OBJCOPY) $(NASM) make

# 外置交付的独立产物；启动 importer cutover 前不把它冒充运行入口。
root-bundle: $(ROOT_BUNDLE)

# 生成 compile_commands.json（供 clang AST / 静态分析使用）。
# 只依赖 make 与 python3，不需要 intercept-build —— 它的名字在各发行版不统一
# （Ubuntu 只在 /usr/bin 暴露带版本后缀的 intercept-build-20）。
compile-db:
	@python3 tools/dev/compile_db.py -o compile_commands.json

clean:
	@echo "  CLEAN $(abspath $(OUTPUT_DIR)) and generated source-tree NASM binaries"
	@find $(OUTPUT_DIR) -mindepth 1 -delete 2>/dev/null || true
	@find src/arch/$(ARCH)/bin -type f -name '*.bin' -delete

copy-esp: $(OBJ_DIR)/zero.efi $(if $(filter 1,$(EXTERNAL_ROOT)),$(ROOT_BUNDLE),)
	cp $(OBJ_DIR)/zero.efi $(ESP_DIR)/efi/boot/bootx64.efi
ifeq ($(EXTERNAL_ROOT),1)
	@mkdir -p $(ESP_DIR)/efi/zero
	cp $(ROOT_BUNDLE) $(ESP_DIR)/efi/zero/root.bnd
endif

run-only:
	qemu-system-x86_64 -drive if=pflash,format=raw,unit=0,readonly=on,file=$(OVMF_PATH) -drive file=fat:rw:$(ESP_DIR),format=raw -machine q35 -smp 4 $(QEMU_EXTRA_ARGS)

build-run: $(OBJ_DIR)/zero.efi copy-esp run-only

.PHONY: all compile-db clean copy-esp run-unittest $(OBJ_DIR)/unittest \
	run-only build-run root-bundle kernel-closure FORCE
