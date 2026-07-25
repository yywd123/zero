ifeq ($(QEMU_INTEGRATION_TEST),1)
override QEMU_EXTRA_ARGS += -device isa-debug-exit,iobase=0xf4,iosize=0x04
endif

UNITTEST_SRCS := $(call find_files,unittests,,".*\.c$$")
UNITTEST_CFLAGS := -std=c23 -g -Wall -Wextra -Werror -pthread
UNITTEST_CFLAGS += -DZERO_HOST_TEST -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\"
UNITTEST_CFLAGS += -Iinclude -Iinclude/arch/$(ARCH) -include include/base.h
UNITTEST_CFLAGS += -Isrc/third-party/uacpi/include
HOST_TEST_OBJ_DIR := $(OBJ_DIR)/host-test
HOST_TEST_C_OBJS := $(patsubst src/%.c,$(HOST_TEST_OBJ_DIR)/src/%.c.o,$(C_SRCS))
HOST_TEST_AS_OBJS := $(patsubst src/%.S,$(HOST_TEST_OBJ_DIR)/src/%.S.o,$(AS_SRCS))
HOST_TEST_OBJS := $(HOST_TEST_C_OBJS) $(HOST_TEST_AS_OBJS)
HOST_TEST_DEPS := $(HOST_TEST_C_OBJS:.o=.d) $(HOST_TEST_AS_OBJS:.o=.o.d)
HOST_TEST_LIB := $(OBJ_DIR)/libzero-host-test.so
UNITTEST_LDFLAGS := -L$(OBJ_DIR) -lzero-host-test -Wl,-z,origin,-rpath,'$$ORIGIN'

$(HOST_TEST_OBJ_DIR)/src/%.c.o: src/%.c $(CONFIG_STAMP)
	@echo "  HOST-CC $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -DZERO_HOST_TEST -o $@ $<

$(HOST_TEST_OBJ_DIR)/src/%.S.o: src/%.S $(CONFIG_STAMP)
	@echo "  HOST-AS $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -DZERO_HOST_TEST $(AS_DRIVER_FLAGS) -o $@ $<

$(HOST_TEST_LIB): $(BIN_OBJS) $(HOST_TEST_OBJS)
	@echo "  HOST-LINK $@"
	@$(CC) $(LDFLAGS) -o $@ $(HOST_TEST_OBJS)

-include $(HOST_TEST_DEPS)

$(OBJ_DIR)/unittest: $(HOST_TEST_LIB) $(CONFIG_STAMP)
	@echo "  MAKE-UNITTEST $@"
	@$(CC) $(UNITTEST_CFLAGS) -o $@ $(UNITTEST_SRCS) $(UNITTEST_LDFLAGS)

check-clean-tree:
	@sh scripts/check-clean-tree.sh

check-repository-static:
	@git diff --check HEAD --
	@git ls-files -z -- '*.sh' | xargs -0 -n 1 sh -n

check-lto: $(OBJ_DIR)/libzero.so
	@sh scripts/check-lto.sh "$(CC)" "$(CONFIG_STAMP)" "$(firstword $(C_OBJS))"

check-release-artifacts: $(OBJ_DIR)/zero.efi
	@python3 scripts/check-release-artifacts.py production \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" "$(SOURCE_DATE_EPOCH)"

check-efi-reproducible: $(OBJ_DIR)/libzero.so
	@sh scripts/check-efi-reproducible.sh "$(OBJCOPY)" \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" \
		"$(SOURCE_DATE_EPOCH)"

run-qemu-relocation-gate:
	@$(MAKE) run-qemu-relocation-gate-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=424242 QEMU_TEST_ITERATIONS=2 QEMU_TEST_INJECT_MASK=0

run-qemu-relocation-gate-variant: all
	@ZERO_QEMU_ACCEL=tcg ZERO_TEST_ITERATIONS=$(QEMU_TEST_ITERATIONS) ZERO_QEMU_SMP=4 \
		ZERO_QEMU_REQUIRE_NO_SKIPS=1 sh scripts/run-efi-relocation-gate.sh \
		"$(OBJCOPY)" "$(OBJ_DIR)/libzero.so" "$(SOURCE_DATE_EPOCH)" \
		"$(OVMF_PATH)"

check-gdbinit: .gdbinit
	@grep -Fqx 'add-symbol-file $(realpath $(OBJ_DIR)/libzero.so) -o $$arg0' .gdbinit
	@echo "GDB variant gate: $(realpath $(OBJ_DIR)/libzero.so)"

build-matrix:
	@sh scripts/run-build-matrix.sh

release-guest-gate:
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=120 \
		ZERO_TEST_SEED=1592594996 ZERO_TEST_ITERATIONS=100 \
		ZERO_TEST_INJECT_MASK=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		$(MAKE) BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-integration

release-interleaving-gate:
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=120 \
		ZERO_TEST_SEED=3237998146 ZERO_TEST_ITERATIONS=10 \
		ZERO_TEST_INJECT_MASK=7 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		$(MAKE) BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-integration

release-error-injection-gate:
	@sh scripts/run-error-injection-gate.sh

release-xapic-gate:
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max,-x2apic ZERO_QEMU_TIMEOUT=120 \
		ZERO_TEST_SEED=424242 ZERO_TEST_ITERATIONS=2 \
		ZERO_TEST_INJECT_MASK=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		$(MAKE) BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-integration

release-fatal-stop-gate:
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=30 \
		$(MAKE) BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-fatal-stop

release-partial-ap-fatal-stop-gate:
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=30 \
		$(MAKE) BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-partial-ap-fatal-stop
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max,-x2apic ZERO_QEMU_TIMEOUT=30 \
		$(MAKE) BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-partial-ap-fatal-stop

milestone-snapshot:
	@set -eu; \
		receipt_dir=$$(mktemp -d "$${TMPDIR:-/tmp}/zero-milestone-receipt.XXXXXX"); \
		receipt="$$receipt_dir/receipt"; \
		cleanup() { rm -f "$$receipt" "$$receipt.tmp."*; rmdir "$$receipt_dir" 2>/dev/null || true; }; \
		trap cleanup 0 HUP INT TERM; \
		nonce=$$(od -An -N32 -tx1 /dev/urandom | tr -d ' \n'); \
		if [ $${#nonce} -ne 64 ]; then \
			printf 'release gate: could not generate receipt nonce\n' >&2; \
			exit 1; \
		fi; \
		start_commit=$$(git rev-parse HEAD); \
		start_tree=$$(git rev-parse HEAD^{tree}); \
		gate_profile=; \
		record_gate() { \
			gate_name=$$1; shift; "$$@"; \
			if [ -n "$$gate_profile" ]; then gate_profile="$$gate_profile,$$gate_name"; \
			else gate_profile=$$gate_name; fi; \
		}; \
		$(MAKE) check-clean-tree; \
		$(MAKE) check-repository-static; \
		record_gate build-matrix $(MAKE) build-matrix; \
		record_gate release-guest-100 $(MAKE) release-guest-gate; \
		record_gate interleaving-10 $(MAKE) release-interleaving-gate; \
		record_gate ahci-injection $(MAKE) release-error-injection-gate; \
		record_gate efi-relocation $(MAKE) run-qemu-relocation-gate; \
		record_gate xapic-fallback $(MAKE) release-xapic-gate; \
		record_gate fatal-stop $(MAKE) release-fatal-stop-gate; \
		record_gate partial-ap-fatal-stop-x2apic-and-xapic \
			$(MAKE) release-partial-ap-fatal-stop-gate; \
		end_commit=$$(git rev-parse HEAD); \
		end_tree=$$(git rev-parse HEAD^{tree}); \
		if [ "$$end_commit" != "$$start_commit" ] || [ "$$end_tree" != "$$start_tree" ]; then \
			printf 'release gate: commit/tree changed during Gate run\n' >&2; \
			exit 1; \
		fi; \
		$(MAKE) check-clean-tree; \
		$(MAKE) BUILD_MODE=release BUILD_ID=git_$$start_commit \
			MILESTONE_RECEIPT="$$receipt" MILESTONE_GATE_NONCE="$$nonce" \
			MILESTONE_GATE_COMMIT="$$start_commit" MILESTONE_GATE_TREE="$$start_tree" \
			MILESTONE_GATE_PROFILE="$$gate_profile" milestone-snapshot-receipt; \
		sh scripts/archive-milestone-snapshot.sh "$$receipt" "$$nonce"

milestone-snapshot-receipt: all check-lto check-release-artifacts check-efi-reproducible
	@set -eu; \
		receipt=$${MILESTONE_RECEIPT:-}; \
		nonce=$${MILESTONE_GATE_NONCE:-}; \
		gate_commit=$${MILESTONE_GATE_COMMIT:-}; \
		gate_tree=$${MILESTONE_GATE_TREE:-}; \
		gate_profile=$${MILESTONE_GATE_PROFILE:-}; \
		case $$receipt in \
			*/zero-milestone-receipt.*/receipt) ;; \
			*) printf 'release gate: invalid receipt path\n' >&2; exit 1 ;; \
		esac; \
		if [ -z "$$receipt" ] || [ -z "$$nonce" ] || [ -z "$$gate_commit" ] || \
		   [ -z "$$gate_tree" ] || [ -z "$$gate_profile" ]; then \
			printf 'release gate: receipt context is incomplete\n' >&2; \
			exit 1; \
		fi; \
		if [ "$$(git rev-parse HEAD)" != "$$gate_commit" ] || \
		   [ "$$(git rev-parse HEAD^{tree})" != "$$gate_tree" ]; then \
			printf 'release gate: commit/tree changed before receipt generation\n' >&2; \
			exit 1; \
		fi; \
		sh scripts/check-clean-tree.sh; \
		tmp="$$receipt.tmp.$$$$"; \
		trap 'rm -f "$$tmp"' 0 HUP INT TERM; \
		{ \
			printf 'format=zero-milestone-gate-receipt-v1\n'; \
			printf 'git_commit=%s\n' "$$gate_commit"; \
			printf 'git_tree=%s\n' "$$gate_tree"; \
			printf 'nonce=%s\n' "$$nonce"; \
			printf 'qemu_accel=tcg\n'; \
			printf 'qemu_artifact_kind=integration\n'; \
			printf 'archived_artifact_kind=production\n'; \
			printf 'archived_artifact_qemu_tested=false\n'; \
			printf 'gate_profile=%s\n' "$$gate_profile"; \
			printf 'elf_path=%s\n' "$(abspath $(OBJ_DIR)/libzero.so)"; \
			printf 'elf_sha256=%s\n' "$$(sha256sum "$(OBJ_DIR)/libzero.so" | awk '{print $$1}')"; \
			printf 'efi_path=%s\n' "$(abspath $(OBJ_DIR)/zero.efi)"; \
			printf 'efi_sha256=%s\n' "$$(sha256sum "$(OBJ_DIR)/zero.efi" | awk '{print $$1}')"; \
			printf 'build_triple=%s\n' "$(BUILD_TRIPLE)"; \
			printf 'source_date_epoch=%s\n' "$(SOURCE_DATE_EPOCH)"; \
			printf 'compiler=%s\n' "$$($(CC) --version | awk 'NR == 1 { print; exit }')"; \
			printf 'objcopy=%s\n' "$$($(OBJCOPY) --version | awk 'NR == 1 { print; exit }')"; \
			printf 'qemu=%s\n' "$$(qemu-system-x86_64 --version | awk 'NR == 1 { print; exit }')"; \
			printf 'ovmf_path=%s\n' "$(abspath $(OVMF_PATH))"; \
			printf 'ovmf_sha256=%s\n' "$$(sha256sum "$(OVMF_PATH)" | awk '{print $$1}')"; \
		} > "$$tmp"; \
		mv "$$tmp" "$$receipt"; \
		trap - 0 HUP INT TERM

run-qemu-integration:
	@$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-100} \
		QEMU_TEST_INJECT_MASK=$${ZERO_TEST_INJECT_MASK:-0}

run-qemu-integration-variant: all copy-esp
	@sh scripts/run-qemu-integration.sh "$(OVMF_PATH)" "$(ESP_DIR)"

run-qemu-fatal-stop:
	@$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=2147483648 \
		ZERO_QEMU_EXPECT_FATAL_STOP=1

run-qemu-partial-ap-fatal-stop:
	@ZERO_QEMU_FATAL_TRIGGER='test: triggering partial AP startup fatal-stop probe' \
		ZERO_QEMU_FATAL_PANIC='panic: test: injected partial AP startup failure' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=128 ZERO_QEMU_EXPECT_FATAL_STOP=1

run-qemu-ahci-quiesce-fatal-stop:
	@ZERO_QEMU_REQUIRE_FATAL_ACK=0 \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=256 ZERO_QEMU_EXPECT_FATAL_STOP=1

run-unittest: $(OBJ_DIR)/unittest
	@echo "  UNITTEST $(abspath $(OBJ_DIR)/unittest)"
	@./$(OBJ_DIR)/unittest

.PHONY: check-clean-tree check-repository-static check-lto check-release-artifacts \
	check-efi-reproducible build-matrix release-guest-gate \
	check-gdbinit release-interleaving-gate release-error-injection-gate \
	release-xapic-gate release-fatal-stop-gate \
	release-partial-ap-fatal-stop-gate \
	run-qemu-relocation-gate run-qemu-relocation-gate-variant \
	milestone-snapshot milestone-snapshot-receipt run-qemu-integration \
	run-qemu-fatal-stop run-qemu-partial-ap-fatal-stop \
	run-qemu-ahci-quiesce-fatal-stop \
	run-qemu-integration-variant run-unittest $(OBJ_DIR)/unittest

# Release prerequisites share generated variants for some runtime-only CPU
# modes. Keep the authoritative aggregate serial when invoked with `make -j`.
.NOTPARALLEL: milestone-snapshot milestone-snapshot-receipt
