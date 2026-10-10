# Root Bundle 专有配置、成员选择与链接配置 owner。
PRODUCTION_INIT_BIN := $(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.bin
PRODUCTION_INIT_ELF := $(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.elf
ROOT_BUNDLE := $(BUNDLE_OBJ_DIR)/root.bnd
# root 映像的装载事实由外部描述生产者拥有：production_init.ld 固定 prelinked 布局，
# scripts/pack-root-bundle.py 打包为 offset-0 启动索引；Kernel 不读 root 派生布局头，
# 只独立校验实际 sealed source（见 doc/implementation/root-bundle-index.md）。
PRODUCTION_INIT_START_OBJ := $(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/production_init.nasm.o
# 成员（member）产物：每个成员是独立装配的产物 —— 自己的源、对象与二进制；父镜像只是把它们链接进
# 同一张映像。内容身份由 scripts/check-member-artifacts.py 在构建期断言，见
# doc/roadmap/boot-environment.md 的 `## Member装载与独立化候选契约`（R3）。
# VT-d production 成员只随 root.bnd 交付；generic 的 embedded 偏差仍登记。
MEMBER_NASM_SRCS := src/arch/$(ARCH)/bin/member/debug_child.nasm \
	src/arch/$(ARCH)/bin/member/registry_child.nasm \
	src/arch/$(ARCH)/bin/member/com2_child.nasm \
	src/arch/$(ARCH)/bin/member/vga_child.nasm
MEMBER_OBJS := $(patsubst src/%.nasm,$(BUNDLE_OBJ_DIR)/src/%.nasm.o,$(MEMBER_NASM_SRCS))
MEMBER_BINS := $(patsubst src/%.nasm,$(BUNDLE_OBJ_DIR)/src/%.bin,$(MEMBER_NASM_SRCS))
# 成员共享的汇编 include（wire 布局等）。nasm 不做依赖跟踪，所以它必须显式出现在
# 成员的装配规则里，否则改 .inc 不会触发成员重建。
MEMBER_INCS := src/arch/$(ARCH)/bin/member/serial_tx_wire.inc
PRODUCTION_INIT_C_OBJ := $(BUNDLE_OBJ_DIR)/user/init/production_init.c.o
PRODUCTION_INIT_RUNTIME_OBJ := $(BUNDLE_OBJ_DIR)/user/runtime/runtime.c.o
PRODUCTION_INIT_REGISTRY_BACKEND_OBJ := \
	$(BUNDLE_OBJ_DIR)/user/service/registry_backend.c.o
PRODUCTION_INIT_REGISTRY_ACTOR_OBJ := $(BUNDLE_OBJ_DIR)/user/service/registry_actor.c.o
PRODUCTION_INIT_REGISTRY_CORE_OBJ := $(BUNDLE_OBJ_DIR)/user/service/core/registry/registry.c.o
PRODUCTION_INIT_REGISTRY_WIRE_OBJ := $(BUNDLE_OBJ_DIR)/user/service/core/registry/registry_wire.c.o
PRODUCTION_INIT_SUPERVISOR_OBJ := $(BUNDLE_OBJ_DIR)/user/service/core/supervisor/supervisor.c.o
PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ := \
	$(BUNDLE_OBJ_DIR)/user/service/core/supervisor/supervisor_runtime.c.o
PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ := \
	$(BUNDLE_OBJ_DIR)/user/service/supervisor_backend.c.o
PRODUCTION_INIT_NATIVE_IMAGE_OBJ := $(BUNDLE_OBJ_DIR)/user/service/core/native_image.c.o
PRODUCTION_INIT_SPAWN_OBJ := $(BUNDLE_OBJ_DIR)/user/service/core/spawn.c.o
PRODUCTION_INIT_DEVICE_CLAIM_SPAWN_OBJ := \
	$(BUNDLE_OBJ_DIR)/user/service/core/device_claim_spawn.c.o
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

# Playground root image: a second occupant of the same root image slot.
#
# The kernel boot path is generic over the slot (container.S incbins whatever
# PRODUCTION_INIT_ELF points at), so selecting a different root image needs no
# kernel source change.  PLAYGROUND=1 redirects the slot and puts every object
# under its own OBJ_VARIANT, so production artifacts are neither rebuilt nor
# affected.  The production init image is not built at all in this mode.
ifeq ($(PLAYGROUND),1)
PLAYGROUND_BIN := $(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/playground.bin
PLAYGROUND_ELF := $(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/playground.elf
PLAYGROUND_START_OBJ := $(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/playground.nasm.o
PLAYGROUND_C_OBJ := $(BUNDLE_OBJ_DIR)/user/playground/playground.c.o
PRODUCTION_INIT_BIN := $(PLAYGROUND_BIN)
PRODUCTION_INIT_ELF := $(PLAYGROUND_ELF)
endif

PRODUCTION_INIT_CFLAGS = -c -std=c23 -O2 -ffreestanding -nostdlib \
	-fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
	-fno-unwind-tables -fno-ident -fno-builtin -ffunction-sections \
	-fdata-sections -mno-red-zone -mcmodel=small -m64 -march=x86-64 \
	-Wall -Wextra -Werror -Iinclude -include include/base.h -MMD -MP
PRODUCTION_INIT_CFLAGS += $(DIAGNOSTIC_COLOR_CFLAGS)
PRODUCTION_INIT_LDFLAGS = -nostdlib --gc-sections -z noexecstack \
	-T src/arch/$(ARCH)/bin/production_init.ld


PRODUCTION_INIT_CFLAGS += -DZERO_ROOT_FIXTURE_EXIT_AFTER_READY=$(ROOT_FIXTURE_EXIT_AFTER_READY) \
	-DZERO_PRODUCTION_SMOKE_INJECT_MASK=$(PRODUCTION_SMOKE_INJECT_MASK) \
	-DZERO_PRODUCTION_DEVICE_ACCEPTANCE=$(if $(filter device-acceptance,$(PRODUCTION_INIT_PROFILE)),1,0) \
	-DZERO_PRODUCTION_ADAPTER_INJECT_MASK=$(PRODUCTION_ADAPTER_INJECT_MASK)
PRODUCTION_INIT_NASM_FLAGS := -DZERO_PRODUCTION_DEVICE_ACCEPTANCE=$(if $(filter device-acceptance,$(PRODUCTION_INIT_PROFILE)),1,0) \
	-DZERO_PRODUCTION_SMOKE_INJECT_MASK=$(PRODUCTION_SMOKE_INJECT_MASK)
