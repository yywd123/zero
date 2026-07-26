ifeq ($(QEMU_INTEGRATION_TEST),1)
override QEMU_EXTRA_ARGS += -device isa-debug-exit,iobase=0xf4,iosize=0x04
endif

UNITTEST_SRCS := $(call find_files,unittests,,".*\.c$$")
UNITTEST_CFLAGS := -std=c23 -g -Wall -Wextra -Werror -pthread
UNITTEST_CFLAGS += -DZERO_HOST_TEST -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\"
UNITTEST_CFLAGS += -Iinclude -Iinclude/arch/$(ARCH) -include include/base.h
UNITTEST_CFLAGS += -Isrc/third-party/uacpi/include
HOST_TEST_OBJ_DIR := $(OBJ_DIR)/host-test
HOST_TEST_C_SRCS := $(C_SRCS) $(SERVICE_SRCS)
HOST_TEST_C_OBJS := $(patsubst src/%.c,$(HOST_TEST_OBJ_DIR)/src/%.c.o,\
	$(HOST_TEST_C_SRCS))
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
	@$(MAKE) check-no-generated-source-artifacts

check-no-generated-source-artifacts:
	@set -eu; artifacts=$$(find src/arch/$(ARCH)/bin -maxdepth 1 -type f -name '*.bin' -print); \
		if [ -n "$$artifacts" ]; then \
			printf 'generated source artifact gate: stale NASM binaries found:\n%s\n' "$$artifacts" >&2; \
			exit 1; \
		fi; \
		printf 'generated source artifact gate: PASS\n'

check-lto: $(OBJ_DIR)/libzero.so
	@sh scripts/check-lto.sh "$(CC)" "$(CONFIG_STAMP)" "$(firstword $(C_OBJS))"

check-kernel-service-isolation: $(OBJ_DIR)/libzero.so
	@python3 scripts/check-kernel-service-isolation.py "$(OBJ_DIR)/libzero.so"

check-release-artifacts: $(OBJ_DIR)/zero.efi check-kernel-service-isolation
	@python3 scripts/check-release-artifacts.py production \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" "$(SOURCE_DATE_EPOCH)" \
		0x1000000 "$(PRODUCTION_INIT_BIN)"

check-production-init: $(PRODUCTION_INIT_BIN)
	@python3 scripts/check-production-init.py \
		"$(PRODUCTION_INIT_ELF)" "$(PRODUCTION_INIT_BIN)"

check-integration-artifacts:
	@$(MAKE) check-integration-artifacts-release-toolchains

check-integration-artifacts-release-toolchains:
	@set -eu; \
		for toolchain in gcc clang; do \
			case $$toolchain in gcc) cc=gcc; cxx=g++;; clang) cc=clang; cxx=clang++;; esac; \
			printf 'integration artifact gate: compiler=%s mode=release\n' "$$toolchain"; \
			$(MAKE) -B check-integration-artifacts-variant QEMU_INTEGRATION_TEST=1 \
				BUILD_MODE=release CC="$$cc" CXX="$$cxx"; \
		done

check-integration-artifacts-variant: $(OBJ_DIR)/zero.efi $(INTEGRATION_PHASE4_ELF)
	@python3 scripts/check-release-artifacts.py integration \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" "$(SOURCE_DATE_EPOCH)"
	@python3 scripts/check-kernel-service-isolation.py "$(OBJ_DIR)/libzero.so" \
		"zero_registry_,zero_supervisor_,zero_spawn_,zero_native_" \
		"$(INTEGRATION_PHASE4_ELF)"

run-production-ready-smoke: $(OBJ_DIR)/zero.efi
	@efi_hash=$$(sha256sum "$(OBJ_DIR)/zero.efi" | awk '{print $$1}'); \
		ZERO_QEMU_ACCEL=$${ZERO_QEMU_ACCEL:-tcg} \
		ZERO_QEMU_CPU=$${ZERO_QEMU_CPU:-max} \
		ZERO_QEMU_SMP=$${ZERO_QEMU_SMP:-4} \
		ZERO_QEMU_TIMEOUT=$${ZERO_QEMU_TIMEOUT:-60} \
		sh scripts/run-production-efi-ready-smoke.sh "$(OVMF_PATH)" \
			"$(OBJ_DIR)/zero.efi" "$$efi_hash"

run-production-efi-ready-smoke: run-production-ready-smoke

check-efi-reproducible: $(OBJ_DIR)/libzero.so
	@sh scripts/check-efi-reproducible.sh "$(OBJCOPY)" \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" \
		"$(SOURCE_DATE_EPOCH)"

run-qemu-relocation-gate:
	@$(MAKE) run-qemu-relocation-gate-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=424242 QEMU_TEST_ITERATIONS=2 QEMU_TEST_INJECT_MASK=0

run-qemu-relocation-gate-variant: all
	@ZERO_QEMU_ACCEL=tcg ZERO_TEST_SEED=$(QEMU_TEST_SEED) \
		ZERO_TEST_ITERATIONS=$(QEMU_TEST_ITERATIONS) \
		ZERO_TEST_INJECT_MASK=$(QEMU_TEST_INJECT_MASK) ZERO_QEMU_SMP=4 \
		ZERO_QEMU_REQUIRE_NO_SKIPS=1 sh scripts/run-efi-relocation-gate.sh \
		"$(OBJCOPY)" "$(OBJ_DIR)/libzero.so" "$(SOURCE_DATE_EPOCH)" \
		"$(OVMF_PATH)"

check-gdbinit: .gdbinit
	@grep -Fqx 'add-symbol-file $(realpath $(OBJ_DIR)/libzero.so) -o $$arg0' .gdbinit
	@echo "GDB variant gate: $(realpath $(OBJ_DIR)/libzero.so)"

build-matrix:
	@sh scripts/run-build-matrix.sh

run-registry-backend-host-test:
	@sh scripts/test-registry-backend-v1.sh

run-registry-actor-host-test:
	@sh scripts/test-registry-actor-v1.sh

run-supervisor-backend-host-test:
	@sh scripts/test-supervisor-backend-v1.sh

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

phase4-fault-gate:
	@MAKE_COMMAND='$(MAKE)' sh scripts/run-phase4-fault-gate.sh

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

release-topology-gate:
	@set -eu; \
		makeflags_short=$${MAKEFLAGS%% *}; case $$makeflags_short in *n*) exit 0;; esac; \
		make_cmd=$$(MAKE_COMMAND='$(MAKE)' sh scripts/resolve-make-command.sh); \
		for smp in 1 2 4 8; do \
			printf 'Release topology Gate: smp=%s skip_policy=%s\n' "$$smp" \
				"$$(if [ "$$smp" -eq 1 ]; then printf remote-only-allowed; else printf none; fi)"; \
			if [ "$$smp" -eq 1 ]; then \
				require_no_skips=0; require_skips=1; \
				expected_skip_names=phase4_registry,futex_fifo_count,futex_unmap_remap,futex_as_isolation,futex_death_cleanup,endpoint_blocking,endpoint_owner_exit,remote_stop,thread_reap_resident,remote_tlb,wqueue_blocked; \
			else \
				require_no_skips=1; require_skips=0; expected_skip_names=; \
			fi; \
			ZERO_QEMU_SMP=$$smp ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=120 \
				ZERO_TEST_SEED=1 ZERO_TEST_ITERATIONS=1 \
				ZERO_TEST_INJECT_MASK=0 ZERO_QEMU_REQUIRE_NO_SKIPS=$$require_no_skips \
				ZERO_QEMU_REQUIRE_SKIPS=$$require_skips \
				ZERO_QEMU_EXPECTED_SKIP_NAMES=$$expected_skip_names \
				"$$make_cmd" BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-integration; \
		done

milestone-snapshot:
	@set -eu; \
		makeflags_short=$${MAKEFLAGS%% *}; case $$makeflags_short in *n*) exit 0;; esac; \
		make_cmd=$$(MAKE_COMMAND='$(MAKE)' sh scripts/resolve-make-command.sh); \
		receipt_dir=$$(mktemp -d "$${TMPDIR:-/tmp}/zero-milestone-receipt.XXXXXX"); \
		receipt="$$receipt_dir/receipt"; \
		private_output="$$receipt_dir/output"; \
		cleanup() { rm -rf -- "$$private_output"; rm -f "$$receipt" "$$receipt.tmp."*; rmdir "$$receipt_dir" 2>/dev/null || true; }; \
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
		"$$make_cmd" check-clean-tree; \
		"$$make_cmd" check-repository-static; \
		record_gate registry-backend-host-gcc-clang \
			"$$make_cmd" run-registry-backend-host-test; \
		record_gate registry-actor-host-gcc-clang \
			"$$make_cmd" run-registry-actor-host-test; \
		record_gate supervisor-backend-host-gcc-clang \
			"$$make_cmd" run-supervisor-backend-host-test; \
		record_gate build-matrix "$$make_cmd" build-matrix; \
		record_gate integration-artifacts-release-gcc-clang \
			"$$make_cmd" check-integration-artifacts; \
		record_gate release-guest-100 "$$make_cmd" release-guest-gate; \
		record_gate interleaving-10 "$$make_cmd" release-interleaving-gate; \
		record_gate ahci-injection "$$make_cmd" release-error-injection-gate; \
		record_gate phase4-fault-gate "$$make_cmd" phase4-fault-gate; \
		record_gate efi-relocation "$$make_cmd" run-qemu-relocation-gate; \
		record_gate xapic-fallback "$$make_cmd" release-xapic-gate; \
		record_gate fatal-stop "$$make_cmd" release-fatal-stop-gate; \
		record_gate partial-ap-fatal-stop-x2apic-and-xapic \
			"$$make_cmd" release-partial-ap-fatal-stop-gate; \
		record_gate release-topology-1-2-4-8 "$$make_cmd" release-topology-gate; \
		end_commit=$$(git rev-parse HEAD); \
		end_tree=$$(git rev-parse HEAD^{tree}); \
		if [ "$$end_commit" != "$$start_commit" ] || [ "$$end_tree" != "$$start_tree" ]; then \
			printf 'release gate: commit/tree changed during Gate run\n' >&2; \
			exit 1; \
		fi; \
		"$$make_cmd" check-clean-tree; \
		receipt_parent=$$(realpath "$$receipt_dir"); \
		private_parent=$$(realpath "$$(dirname "$$private_output")"); \
		if [ ! -d "$$receipt_dir" ] || [ "$$private_parent" != "$$receipt_parent" ] || \
		   [ -e "$$private_output" ]; then \
			printf 'release gate: invalid private output parent/state\n' >&2; exit 1; \
		fi; \
		mkdir "$$private_output"; \
		"$$make_cmd" -B OUTPUT_DIR="$$private_output" BUILD_MODE=release BUILD_ID=git_$$start_commit \
			all check-lto check-release-artifacts check-efi-reproducible; \
		record_gate production-static-full-commit true; \
		production_obj_dir="$$private_output/obj/release/$(ARCH)-$(TOOLCHAIN_ID)"; \
		production_elf="$$production_obj_dir/libzero.so"; \
		production_efi="$$production_obj_dir/zero.efi"; \
		production_init="$$production_obj_dir/src/arch/$(ARCH)/bin/production_init.bin"; \
		production_hash=$$(sha256sum "$$production_efi" | awk '{print $$1}'); \
		ZERO_QEMU_ACCEL=tcg ZERO_QEMU_CPU=max ZERO_QEMU_SMP=4 ZERO_QEMU_TIMEOUT=60 \
			sh scripts/run-production-efi-ready-smoke.sh "$(OVMF_PATH)" \
				"$$production_efi" "$$production_hash"; \
		record_gate production-smoke-exact-hash true; \
		if [ "$$(git rev-parse HEAD)" != "$$start_commit" ] || \
		   [ "$$(git rev-parse HEAD^{tree})" != "$$start_tree" ]; then \
			printf 'release gate: commit/tree changed before receipt generation\n' >&2; \
			exit 1; \
		fi; \
		sh scripts/check-clean-tree.sh; \
		tmp="$$receipt.tmp.$$$$"; \
		{ \
			printf 'format=zero-milestone-gate-receipt-v1\n'; \
			printf 'git_commit=%s\n' "$$start_commit"; \
			printf 'git_tree=%s\n' "$$start_tree"; \
			printf 'nonce=%s\n' "$$nonce"; \
			printf 'qemu_accel=tcg\n'; \
			printf 'qemu_artifact_kind=integration-and-production-smoke\n'; \
			printf 'archived_artifact_kind=production\n'; \
			printf 'archived_artifact_qemu_tested=true\n'; \
			printf 'production_smoke_sha256=%s\n' "$$production_hash"; \
			printf 'gate_profile=%s\n' "$$gate_profile"; \
			printf 'elf_path=%s\n' "$$(realpath "$$production_elf")"; \
			printf 'elf_sha256=%s\n' "$$(sha256sum "$$production_elf" | awk '{print $$1}')"; \
			printf 'efi_path=%s\n' "$$(realpath "$$production_efi")"; \
			printf 'efi_sha256=%s\n' "$$production_hash"; \
			printf 'production_init_path=%s\n' "$$(realpath "$$production_init")"; \
			printf 'production_init_sha256=%s\n' "$$(sha256sum "$$production_init" | awk '{print $$1}')"; \
			printf 'build_triple=%s\n' "$$(awk -F= '$$1 == "BUILD_TRIPLE" { print $$2; exit }' \
				"$$production_obj_dir/.build-config")"; \
			printf 'source_date_epoch=%s\n' "$(SOURCE_DATE_EPOCH)"; \
			printf 'compiler=%s\n' "$$($(CC) --version | awk 'NR == 1 { print; exit }')"; \
			printf 'objcopy=%s\n' "$$($(OBJCOPY) --version | awk 'NR == 1 { print; exit }')"; \
			printf 'qemu=%s\n' "$$(qemu-system-x86_64 --version | awk 'NR == 1 { print; exit }')"; \
			printf 'ovmf_path=%s\n' "$(abspath $(OVMF_PATH))"; \
			printf 'ovmf_sha256=%s\n' "$$(sha256sum "$(OVMF_PATH)" | awk '{print $$1}')"; \
		} > "$$tmp"; \
		mv "$$tmp" "$$receipt"; \
		MILESTONE_BUILD_PLATFORM='$(BUILD_PLATFORM)' MILESTONE_ARCH='$(ARCH)' \
			sh scripts/archive-milestone-snapshot.sh "$$receipt" "$$nonce"

run-qemu-integration:
	@$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-100} \
		QEMU_TEST_INJECT_MASK=$${ZERO_TEST_INJECT_MASK:-0}

run-qemu-integration-variant: all copy-esp
	@sh scripts/run-qemu-integration.sh "$(OVMF_PATH)" "$(ESP_DIR)" \
		"$${ZERO_QEMU_EXPECTED_TEST_COUNT:-52}"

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

run-unittest: run-registry-backend-host-test run-registry-actor-host-test \
		$(OBJ_DIR)/unittest
	@echo "  UNITTEST $(abspath $(OBJ_DIR)/unittest)"
	@./$(OBJ_DIR)/unittest

.PHONY: check-clean-tree check-repository-static check-no-generated-source-artifacts \
	check-lto check-release-artifacts \
	check-kernel-service-isolation \
	check-production-init \
	check-integration-artifacts check-integration-artifacts-release-toolchains \
	check-integration-artifacts-variant \
	run-production-ready-smoke \
	check-efi-reproducible build-matrix run-registry-backend-host-test \
	run-registry-actor-host-test \
	run-supervisor-backend-host-test release-guest-gate \
	check-gdbinit release-interleaving-gate release-error-injection-gate \
	phase4-fault-gate \
	release-xapic-gate release-fatal-stop-gate \
	release-partial-ap-fatal-stop-gate release-topology-gate \
	run-qemu-relocation-gate run-qemu-relocation-gate-variant \
	milestone-snapshot run-production-ready-smoke \
	run-production-efi-ready-smoke run-qemu-integration \
	run-qemu-fatal-stop run-qemu-partial-ap-fatal-stop \
	run-qemu-ahci-quiesce-fatal-stop \
	run-qemu-integration-variant run-unittest $(OBJ_DIR)/unittest

# Release prerequisites share generated variants for some runtime-only CPU
# modes. Keep the authoritative aggregate serial when invoked with `make -j`.
.NOTPARALLEL: milestone-snapshot
