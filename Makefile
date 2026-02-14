ARCH ?= x86_64

# debug, release
BUILD_MODE ?= debug
BUILD_PLATFORM ?= linux

QEMU_EXTRA_ARGS :=

GIT_DESCRIBE := $(shell git describe --tags --always --dirty 2>/dev/null || echo unknown)
BUILD_ID ?= $(if $(GIT_DESCRIBE),$(subst -,_,git_$(GIT_DESCRIBE)),unknown)

BUILD_TRIPLE := $(BUILD_PLATFORM)-$(ARCH)-$(BUILD_ID)
ifeq ($(BUILD_MODE),debug)
		BUILD_TRIPLE := $(BUILD_TRIPLE)\#debug
endif

NASM = nasm
CC = $(COMPILER_PREFIX)gcc
CXX = $(COMPILER_PREFIX)g++
LD = $(COMPILER_PREFIX)ld
AR = $(COMPILER_PREFIX)ar
STRIP = $(COMPILER_PREFIX)strip
OBJCOPY = $(COMPILER_PREFIX)objcopy

OVMF_PATH ?= ./OVMF_CODE_4M.fd

OUTPUT_DIR := output
OBJ_DIR := $(OUTPUT_DIR)/obj/$(BUILD_MODE)/$(ARCH)
ESP_DIR := $(OUTPUT_DIR)/esp/$(ARCH)

CFLAGS = -c -g -ffreestanding -nostdlib -fdata-sections -ffunction-sections -Wall -Wextra -Werror -trigraphs -Iinclude -include include/base.h -MMD -MP
LDFLAGS = -flto -nostdlib -nostartfiles -Tsrc/arch/$(ARCH)/linker.ld -shared -Wl,-Bsymbolic,-Bstatic,-gc-sections,--build-id=sha1

ifeq ($(BUILD_MODE),debug)
CFLAGS += -DDEBUG -O0
else ifeq ($(BUILD_MODE),release)
CFLAGS += -O2
else
$(error Invalid build mode: $(BUILD_MODE))
endif

ifeq ($(ARCH),x86_64)
CFLAGS += -mcmodel=large -m64
else
$(error Invalid target arch: $(ARCH))
endif

CFLAGS += -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\" -Iinclude/arch/$(ARCH)

$(shell mkdir -p $(OBJ_DIR) $(ESP_DIR)/efi/boot)

default: all

FIND_REGEX_TEMPLATE := \#\#REGEX\#\#
FIND_FLAGS := -regextype posix-extended -regex $(FIND_REGEX_TEMPLATE) -type f

define find_files
$(shell find $1 $2 $(subst $(FIND_REGEX_TEMPLATE),$3,$(FIND_FLAGS)))
endef

C_SRCS := $(call find_files,src,! -path "src/arch/*",".*\.c$$")
C_SRCS += $(call find_files,src/arch/$(ARCH),,".*\.c$$")
AS_SRCS := $(call find_files,src,! -path "src/arch/*",".*\.S$$")
AS_SRCS += $(call find_files,src/arch/$(ARCH),,".*\.S$$")
UNITTEST_SRCS := $(call find_files,unittests,,".*\.c$$")

C_OBJS := $(patsubst src/%.c,$(OBJ_DIR)/src/%.c.o,$(C_SRCS))
AS_OBJS := $(patsubst src/%.S,$(OBJ_DIR)/src/%.S.o,$(AS_SRCS))
OBJS := $(C_OBJS) $(AS_OBJS)

BIN_SRCS := $(call find_files,src/arch/$(ARCH)/bin/,,".*\.nasm$$")
BIN_OBJS := $(patsubst src/arch/$(ARCH)/bin/%.nasm,src/arch/$(ARCH)/bin/%.bin,$(BIN_SRCS))

$(OBJ_DIR)/zero.efi: $(OBJ_DIR)/libzero.so
	@echo "  EFI $@"
	@$(OBJCOPY) -j .text -j .data -j .rela.dyn -j .reloc -j .note.gnu.build-id --target efi-app-x86_64 --subsystem efi-app $< $@
	@$(OBJCOPY) -R .reloc --strip-all $@

$(OBJ_DIR)/libzero.so: $(BIN_OBJS) $(OBJS) 
	@echo "  LINK $@"
	@$(CC) $(LDFLAGS) -o $@ $(OBJS)

$(OBJ_DIR)/%.c.o: %.c
	@echo "  CC $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -o $@ $<

%.bin: %.nasm
	@echo "  NASM $@"
	@$(NASM) -o $@ $<

$(OBJ_DIR)/%.S.o: %.S
	@echo "  AS $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -Wa,--MD,$@.d.tmp -o $@ $<
	@sed -e 's| /tmp/[^ ]*\.[sS]||g' $@.d.tmp > $@.d
	@rm $@.d.tmp

$(OBJ_DIR)/unittest: $(OBJ_DIR)/libzero.so
	@echo "  MAKE-UNITTEST $@"
	@$(CC) -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\" -Iinclude -Iinclude/arch/$(ARCH) -include include/base.h -o $@ $(UNITTEST_SRCS) -lzero -L$(OBJ_DIR)

.gdbinit:
	@echo "define load_dbgsym \nadd-symbol-file $(realpath $(OBJ_DIR)/libzero.so) -o \$$arg0 \nend" > .gdbinit

DEPS = $(OBJS:.o=.d)
DEPS += $(AS_OBJS:.o=.o.d)
-include $(DEPS)

all: $(OBJ_DIR)/zero.efi $(OBJ_DIR)/unittest

clean:
	rm -f $(OBJS) $(DEPS) $(BIN_OBJS)

clean-all:
	rm -rf $(OUTPUT_DIR)/

copy-esp:
	cp $(OBJ_DIR)/zero.efi $(ESP_DIR)/efi/boot/bootx64.efi

run-only: .gdbinit
	qemu-system-x86_64 -pflash $(OVMF_PATH) -hda fat:rw:$(ESP_DIR) -machine q35 -net none -smp 4 -serial stdio -s $(QEMU_EXTRA_ARGS)

build-run: $(OBJ_DIR)/zero.efi copy-esp run-only

run-unittest: $(OBJ_DIR)/unittest
	@echo "  UNITTEST"
	@LD_LIBRARY_PATH=$(OBJ_DIR) ./$(OBJ_DIR)/unittest

.PHONY: all clean run run-unittest $(OBJ_DIR)/unittest