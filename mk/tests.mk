ifeq ($(QEMU_INTEGRATION_TEST),1)
override QEMU_EXTRA_ARGS += -device isa-debug-exit,iobase=0xf4,iosize=0x04
endif

UNITTEST_SRCS := $(call find_files,unittests,,".*\.c$$")
UNITTEST_SRCS += src/integration/manifest.c
UNITTEST_SRCS += src/integration/user/smoke_supervisor_plan.c
UNITTEST_CFLAGS := -std=c23 -g -Wall -Wextra -Werror -pthread
UNITTEST_CFLAGS += -DZERO_HOST_TEST -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\"
UNITTEST_CFLAGS += -DZERO_DEVICE_V1_REGRESSION=$(ZERO_DEVICE_V1_REGRESSION)
ifeq ($(ZERO_DEVICE_V1_REGRESSION),1)
UNITTEST_CFLAGS += -Iregression/include -Iunittests
endif
UNITTEST_CFLAGS += -Iinclude -Iinclude/arch/$(ARCH) -include include/base.h
UNITTEST_CFLAGS += -Isrc/third-party/uacpi/include
HOST_TEST_OBJ_DIR := $(OBJ_DIR)/host-test
HOST_TEST_C_SRCS := $(C_SRCS) $(SERVICE_SRCS)
HOST_TEST_C_SRCS := $(sort $(HOST_TEST_C_SRCS))
HOST_TEST_C_OBJS := $(patsubst %.c,$(HOST_TEST_OBJ_DIR)/%.c.o,\
	$(HOST_TEST_C_SRCS))
HOST_TEST_AS_OBJS := $(patsubst src/%.S,$(HOST_TEST_OBJ_DIR)/src/%.S.o,$(AS_SRCS))
HOST_TEST_OBJS := $(HOST_TEST_C_OBJS) $(HOST_TEST_AS_OBJS)
HOST_TEST_DEPS := $(HOST_TEST_C_OBJS:.o=.d) $(HOST_TEST_AS_OBJS:.o=.o.d)
HOST_TEST_LIB := $(OBJ_DIR)/libzero-host-test.so
UNITTEST_LDFLAGS := -L$(OBJ_DIR) -lzero-host-test -Wl,-z,origin,-rpath,'$$ORIGIN'

$(HOST_TEST_OBJ_DIR)/%.c.o: %.c $(CONFIG_STAMP)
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

$(OBJ_DIR)/unittest: $(HOST_TEST_LIB) $(CONFIG_STAMP) $(UNITTEST_SRCS) \
		include/zero/experimental/device.h include/integration/smoke_supervisor.h
	@echo "  MAKE-UNITTEST $@"
	@$(CC) $(UNITTEST_CFLAGS) -o $@ $(UNITTEST_SRCS) $(UNITTEST_LDFLAGS)

$(OBJ_DIR)/device-v1-regression-unittest: $(HOST_TEST_LIB) $(CONFIG_STAMP) \
		$(DEVICE_V1_REGRESSION_UNITTEST_SRCS)
	@echo "  MAKE-V1-UNITTEST $@"
	@$(CC) $(UNITTEST_CFLAGS) -o $@ \
		$(DEVICE_V1_REGRESSION_UNITTEST_SRCS) $(UNITTEST_LDFLAGS)

check-clean-tree:
	@sh scripts/check-clean-tree.sh

check-repository-static: check-abi-namespace check-device-v1-source-manifest \
		check-capability-escrow-source \
		check-active-device-integration-source check-active-wait-operation-source \
		check-early-direct-map-source check-ap-fatal-entry-source \
		check-interrupt-lifecycle-source \
		check-integration-hook-boundary \
		check-vtd-capability-source \
		check-integration-vector-budget \
		check-efi-relocator-source \
		check-boot-env-boundary \
		check-test-manifest-source \
		check-production-profile-source \
		check-device-boundaries check-integration-layout check-integration-catalog \
		check-public-headers check-production-includes check-repository-layout \
		check-compile-commands check-diff check-shell-syntax \
		check-no-generated-source-artifacts check-scaffold

check-compile-commands:
	@python3 scripts/check-compile-commands.py

check-capability-escrow-source:
	@python3 scripts/check-capability-escrow-source.py

check-diff:
	@git diff --check HEAD --

check-shell-syntax:
	@git ls-files -z --cached --others --exclude-standard -- '*.sh' scaffold \
		| xargs -0 sh -c \
		'for file do [ ! -e "$$file" ] || sh -n "$$file"; done' sh

check-test-manifest-source:
	@python3 scripts/check-test-manifest-source.py

check-scaffold:
	@python3 -m py_compile tools/scaffold/*.py tools/scaffold/tests/*.py \
		scripts/write-integration-test-manifest.py \
		scripts/read-integration-test-manifest.py
	@python3 -m unittest discover -s tools/scaffold/tests

check-abi-namespace:
	@python3 scripts/check-abi-namespace.py

check-device-v1-source-manifest:
	@python3 scripts/check-device-v1-source-manifest.py

check-active-device-integration-source:
	@python3 scripts/check-active-device-integration-source.py

check-active-wait-operation-source:
	@python3 scripts/check-active-wait-operation-source.py

check-early-direct-map-source:
	@python3 scripts/check-early-direct-map-source.py

check-ap-fatal-entry-source:
	@python3 scripts/check-ap-fatal-entry-source.py

check-interrupt-lifecycle-source:
	@python3 scripts/check-interrupt-lifecycle-source.py

check-integration-hook-boundary:
	@python3 scripts/check-integration-hook-boundary.py

check-vtd-capability-source:
	@python3 scripts/check-vtd-capability-source.py

check-integration-vector-budget:
	@python3 scripts/check-integration-vector-budget.py

check-efi-relocator-source:
	@python3 scripts/check-efi-relocator-source.py

check-boot-env-boundary:
	@python3 scripts/check-boot-env-boundary.py

check-production-profile-source:
	@python3 scripts/check-production-profile-source.py

check-device-boundaries:
	@python3 scripts/check-device-boundaries.py

check-integration-layout:
	@python3 scripts/check-integration-layout.py

check-integration-catalog:
	@python3 scripts/check-integration-catalog.py

check-public-headers:
	@CC="$(CC)" python3 scripts/check-public-headers.py

check-production-includes:
	@python3 scripts/check-production-includes.py

check-repository-layout:
	@python3 scripts/check-repository-layout.py

check-no-generated-source-artifacts:
	@set -eu; artifacts=$$(find src/arch/$(ARCH)/bin \
		regression/src/arch/$(ARCH)/bin -type f -name '*.bin' -print); \
		if [ -n "$$artifacts" ]; then \
			printf 'generated source artifact gate: stale NASM binaries found:\n%s\n' "$$artifacts" >&2; \
			exit 1; \
		fi; \
		printf 'generated source artifact gate: PASS\n'

check-lto: $(OBJ_DIR)/libzero.so
	@sh scripts/check-lto.sh "$(CC)" "$(CONFIG_STAMP)" "$(firstword $(C_OBJS))"

check-kernel-service-isolation: $(OBJ_DIR)/libzero.so
	@python3 scripts/check-kernel-service-isolation.py "$(OBJ_DIR)/libzero.so"

check-release-artifacts: check-abi-namespace $(OBJ_DIR)/zero.efi \
		check-kernel-service-isolation
	@python3 scripts/check-release-artifacts.py production \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" "$(SOURCE_DATE_EPOCH)" \
		0x1000000 "$(PRODUCTION_INIT_BIN)" "$(PRODUCTION_INIT_PROFILE)"

check-production-init: $(PRODUCTION_INIT_BIN)
	@python3 scripts/check-production-init.py \
		"$(PRODUCTION_INIT_ELF)" "$(PRODUCTION_INIT_BIN)" \
		"$(PRODUCTION_INIT_PROFILE)"

check-integration-artifacts:
	@$(MAKE) check-integration-artifacts-release-toolchains

check-integration-artifacts-release-toolchains:
	@set -eu; \
		for toolchain in gcc clang; do \
			case $$toolchain in gcc) cc=gcc; cxx=g++;; clang) cc=clang; cxx=clang++;; esac; \
			printf 'integration artifact gate: compiler=%s mode=release\n' "$$toolchain"; \
			$(MAKE) -B check-integration-artifacts-variant QEMU_INTEGRATION_TEST=1 \
				ZERO_DEVICE_V1_REGRESSION=0 \
				BUILD_MODE=release CC="$$cc" CXX="$$cxx"; \
		done

check-integration-artifacts-variant: $(OBJ_DIR)/zero.efi \
		$(REGISTRY_BROKER_ELF) $(RING3_SMOKE_SUPERVISOR_ELF) \
		$(RING3_SMOKE_SUPERVISOR_BIN) $(INTEGRATION_RUNTIME_PAYLOAD_BIN)
	@python3 scripts/check-release-artifacts.py integration \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" "$(SOURCE_DATE_EPOCH)"
	@python3 scripts/check-kernel-service-isolation.py "$(OBJ_DIR)/libzero.so" \
		"zero_experimental_registry_,zero_supervisor_,zero_spawn_,zero_native_" \
		"$(REGISTRY_BROKER_ELF)"
	@python3 scripts/check-ring3-smoke-supervisor.py \
		"$(RING3_SMOKE_SUPERVISOR_ELF)" "$(RING3_SMOKE_SUPERVISOR_BIN)" \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi"
	@python3 scripts/check-active-device-integration-artifacts.py \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi"
	@python3 scripts/check-runtime-payload-artifact-isolation.py \
		"$(CURDIR)" "$(MAKE)" "$(OBJ_DIR)/libzero.so" \
		"$(OBJ_DIR)/zero.efi" "$(INTEGRATION_RUNTIME_PAYLOAD_BIN)" \
		"$(BUILD_MODE)" "$(CC)" "$(CXX)" "$(ZERO_DEVICE_V1_REGRESSION)"

check-device-v1-regression-artifacts:
	@$(MAKE) check-device-v1-regression-artifacts-variant \
		QEMU_INTEGRATION_TEST=1 ZERO_DEVICE_V1_REGRESSION=1 \
		QEMU_TEST_ITERATIONS=1 BUILD_MODE=release

check-device-v1-regression-artifacts-variant: $(OBJ_DIR)/zero.efi \
		$(INTEGRATION_PHASE5_ELF)
	@python3 scripts/check-release-artifacts.py integration \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" "$(SOURCE_DATE_EPOCH)"
	@python3 scripts/check-device-v1-regression-artifacts.py \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" \
		"$(INTEGRATION_PHASE5_ELF)" "$(SYNTHETIC_DRIVER_V1_ELF)"

check-active-device-integration-artifacts:
	@$(MAKE) check-active-device-integration-artifacts-variant \
		QEMU_INTEGRATION_TEST=1 QEMU_TEST_PROFILE=active-device-only \
		ZERO_DEVICE_V1_REGRESSION=0 QEMU_TEST_ITERATIONS=1 BUILD_MODE=release

check-active-device-integration-artifacts-variant: $(OBJ_DIR)/zero.efi
	@python3 scripts/check-release-artifacts.py integration \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" "$(SOURCE_DATE_EPOCH)"
	@python3 scripts/check-active-device-integration-artifacts.py \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi"

run-production-ready-smoke: $(OBJ_DIR)/zero.efi
	@efi_hash=$$(sha256sum "$(OBJ_DIR)/zero.efi" | awk '{print $$1}'); \
		ZERO_QEMU_ACCEL=$${ZERO_QEMU_ACCEL:-tcg} \
		ZERO_QEMU_CPU=$${ZERO_QEMU_CPU:-max} \
		ZERO_QEMU_SMP=$${ZERO_QEMU_SMP:-4} \
		ZERO_QEMU_TIMEOUT=$${ZERO_QEMU_TIMEOUT:-60} \
		ZERO_BUILD_DESCRIBE='$(GIT_DESCRIBE)' \
		ZERO_BUILD_TRIPLE='$(BUILD_TRIPLE)' \
		ZERO_BUILD_TOOLCHAIN='$(TOOLCHAIN_ID)' \
		ZERO_BUILD_MODE='$(BUILD_MODE)' \
		ZERO_SYMBOL_PATH='$(OBJ_DIR)/libzero.so' \
		sh scripts/run-production-efi-ready-smoke.sh "$(OVMF_PATH)" \
			"$(OBJ_DIR)/zero.efi" "$$efi_hash" "$(PRODUCTION_INIT_PROFILE)"

run-production-generic-ready-smoke:
	@$(MAKE) PRODUCTION_INIT_PROFILE=generic run-production-ready-smoke

run-production-vtd-capability-smoke:
	@ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY=1 $(MAKE) \
		PRODUCTION_INIT_PROFILE=generic run-production-ready-smoke

run-production-dmar-topology-smoke: run-production-vtd-capability-smoke

run-production-q35-acceptance-smoke:
	@$(MAKE) PRODUCTION_INIT_PROFILE=q35-acceptance run-production-ready-smoke

run-production-q35-adapter-regression:
	@ZERO_PRODUCTION_ADAPTER_REGRESSION=1 $(MAKE) \
		PRODUCTION_INIT_PROFILE=q35-acceptance PRODUCTION_ADAPTER_INJECT_MASK=7 \
		run-production-ready-smoke

run-production-efi-ready-smoke: run-production-ready-smoke

check-efi-reproducible: $(OBJ_DIR)/libzero.so
	@sh scripts/check-efi-reproducible.sh "$(OBJCOPY)" \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" \
		"$(SOURCE_DATE_EPOCH)"

run-qemu-relocation-gate:
	@ZERO_QEMU_TIMEOUT=120 $(MAKE) run-qemu-relocation-gate-variant QEMU_INTEGRATION_TEST=1 \
		ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=424242 QEMU_TEST_ITERATIONS=2 QEMU_TEST_INJECT_MASK=0

run-qemu-clang-relocation-gate:
	@ZERO_QEMU_TIMEOUT=120 $(MAKE) CC=clang CXX=clang++ \
		run-qemu-relocation-gate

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
	@sh scripts/test-registry-backend.sh

run-registry-actor-host-test:
	@sh scripts/test-registry-actor.sh

run-supervisor-backend-host-test:
	@sh scripts/test-supervisor-backend.sh

release-guest-gate:
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=300 \
		ZERO_TEST_SEED=1592594996 ZERO_TEST_ITERATIONS=16 \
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

run-qemu-ap-startup-gate:
	@set -eu; \
		if [ ! -r /dev/kvm ] || [ ! -w /dev/kvm ]; then \
			printf 'AP startup Gate requires readable and writable /dev/kvm\n' >&2; \
			exit 1; \
		fi; \
		make_cmd=$$(MAKE_COMMAND='$(MAKE)' sh scripts/resolve-make-command.sh); \
		for config in 'tcg|max|2' 'kvm|max|2' 'kvm|max|4' 'kvm|max,-x2apic|2'; do \
			accel=$${config%%|*}; rest=$${config#*|}; cpu=$${rest%%|*}; smp=$${rest#*|}; \
			printf 'AP startup Gate: accel=%s cpu=%s smp=%s\n' "$$accel" "$$cpu" "$$smp"; \
			ZERO_QEMU_ACCEL=$$accel ZERO_QEMU_CPU=$$cpu ZERO_QEMU_SMP=$$smp \
				ZERO_QEMU_TIMEOUT=60 ZERO_QEMU_REQUIRE_COMPLETE_TOPOLOGY=1 \
				"$$make_cmd" run-qemu-active-device-integration; \
		done

run-qemu-clang-integration:
	@ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=120 \
		ZERO_TEST_SEED=424242 ZERO_TEST_ITERATIONS=2 \
		ZERO_TEST_INJECT_MASK=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		$(MAKE) BUILD_MODE=release CC=clang CXX=clang++ \
			ZERO_QEMU_ACCEL=tcg run-qemu-integration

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
				expected_skip_names=phase4_registry,futex_fifo_count,futex_unmap_remap,futex_as_isolation,futex_death_cleanup,endpoint_blocking,endpoint_owner_exit,active_epoch1_vga_resident_revoke,remote_stop,thread_reap_resident,remote_tlb; \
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
		record_gate active-integration-artifacts-release-gcc-clang \
			"$$make_cmd" check-integration-artifacts; \
		record_gate active-release-guest-16 "$$make_cmd" release-guest-gate; \
		record_gate clang-active-release-2 "$$make_cmd" run-qemu-clang-integration; \
		record_gate active-interleaving-10 "$$make_cmd" release-interleaving-gate; \
		record_gate phase6-waitset-release-10 env ZERO_TEST_ITERATIONS=10 \
			"$$make_cmd" BUILD_MODE=release run-qemu-phase6-waitset; \
		record_gate phase6-call-release-10 env ZERO_TEST_ITERATIONS=10 \
			"$$make_cmd" BUILD_MODE=release run-qemu-call-completion-integration; \
		record_gate ahci-injection "$$make_cmd" release-error-injection-gate; \
		record_gate phase4-fault-gate "$$make_cmd" phase4-fault-gate; \
		record_gate efi-relocation-gcc "$$make_cmd" run-qemu-relocation-gate; \
		record_gate efi-relocation-clang "$$make_cmd" run-qemu-clang-relocation-gate; \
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
			PRODUCTION_INIT_PROFILE=generic \
			all check-lto check-release-artifacts check-efi-reproducible; \
		record_gate production-generic-static-full-commit true; \
		production_obj_dir="$$private_output/obj/release/$(ARCH)-$(TOOLCHAIN_ID)-production-generic"; \
		production_elf="$$production_obj_dir/libzero.so"; \
		production_efi="$$production_obj_dir/zero.efi"; \
		production_init="$$production_obj_dir/src/arch/$(ARCH)/bin/production_init.bin"; \
		production_hash=$$(sha256sum "$$production_efi" | awk '{print $$1}'); \
		ZERO_QEMU_ACCEL=tcg ZERO_QEMU_CPU=max ZERO_QEMU_SMP=4 ZERO_QEMU_TIMEOUT=60 \
			sh scripts/run-production-efi-ready-smoke.sh "$(OVMF_PATH)" \
				"$$production_efi" "$$production_hash" generic; \
		record_gate production-generic-smoke-exact-hash true; \
		record_gate production-q35-acceptance-smoke env ZERO_QEMU_TIMEOUT=120 \
			"$$make_cmd" BUILD_MODE=release run-production-q35-acceptance-smoke; \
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
			printf 'qemu_integration_profile=active+phase6-waitset+phase6-call\n'; \
			printf 'qemu_integration_tests_per_iteration=54+6+2\n'; \
			printf 'device_v1_regression_included=false\n'; \
			printf 'archived_artifact_kind=production\n'; \
			printf 'archived_artifact_qemu_tested=true\n'; \
			printf 'production_smoke_sha256=%s\n' "$$production_hash"; \
			printf 'production_init_profile=generic\n'; \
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
	@ZERO_QEMU_TEST_PROFILE=active ZERO_QEMU_REQUIRE_PHASE5_MARKER=0 \
		ZERO_QEMU_REQUIRED_LOG='test: active epoch1 owner-death cleanup verified' \
		ZERO_QEMU_EXPECTED_TEST_COUNT=54 \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=active \
		ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-16} \
		QEMU_TEST_INJECT_MASK=$${ZERO_TEST_INJECT_MASK:-0}

run-qemu-integration-variant: all copy-esp
	@ZERO_BUILD_DESCRIBE='$(GIT_DESCRIBE)' \
		ZERO_BUILD_TRIPLE='$(BUILD_TRIPLE)' \
		ZERO_BUILD_TOOLCHAIN='$(TOOLCHAIN_ID)' \
		ZERO_BUILD_MODE='$(BUILD_MODE)' \
		ZERO_SYMBOL_PATH='$(OBJ_DIR)/libzero.so' \
		ZERO_TEST_SEED='$(QEMU_TEST_SEED)' \
		ZERO_TEST_ITERATIONS='$(QEMU_TEST_ITERATIONS)' \
		ZERO_TEST_INJECT_MASK='$(QEMU_TEST_INJECT_MASK)' \
		ZERO_QEMU_TEST_PROFILE='$(QEMU_TEST_PROFILE)' \
		sh scripts/run-qemu-integration.sh "$(OVMF_PATH)" "$(ESP_DIR)" \
		"$${ZERO_QEMU_EXPECTED_TEST_COUNT:-54}" "$(OBJ_DIR)/zero.efi"

run-qemu-active-device-integration:
	@ZERO_QEMU_TEST_PROFILE=active-device-only \
		ZERO_QEMU_REQUIRE_PHASE5_MARKER=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=3 ZERO_TEST_ITERATIONS=1 \
		ZERO_QEMU_REQUIRED_LOG='test: active epoch1 owner-death cleanup verified' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=active-device-only ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=0

run-qemu-endpoint-integration:
	@ZERO_QEMU_TEST_PROFILE=endpoint-only \
		ZERO_QEMU_REQUIRE_PHASE5_MARKER=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=2 ZERO_TEST_ITERATIONS=1 \
		ZERO_QEMU_REQUIRED_LOG='test: complete iterations=1 executed=2 skipped=0 failures=0' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=endpoint-only ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=0

run-qemu-wait-operation-integration:
	@ZERO_QEMU_TEST_PROFILE=wait-operation-only \
		ZERO_QEMU_REQUIRE_PHASE5_MARKER=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=2 \
		ZERO_QEMU_REQUIRED_LOG='test: complete iterations=' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=wait-operation-only ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-30} \
		QEMU_TEST_INJECT_MASK=0

run-qemu-waitset-infrastructure:
	@ZERO_QEMU_TEST_PROFILE=phase6-waitset \
		ZERO_QEMU_REQUIRE_PHASE5_MARKER=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=6 \
		ZERO_QEMU_REQUIRED_LOG='test: phase6 waitset blocked thread death verified' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=phase6-waitset ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-1} \
		QEMU_TEST_INJECT_MASK=$${ZERO_TEST_INJECT_MASK:-0}

run-qemu-phase6-waitset: run-qemu-waitset-infrastructure

run-qemu-call-completion-integration:
	@ZERO_QEMU_TEST_PROFILE=phase6-call-completion \
		ZERO_QEMU_REQUIRE_PHASE5_MARKER=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=2 \
		ZERO_QEMU_REQUIRED_LOG='test: phase6 public call ABI verified' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=phase6-call-completion ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-1} \
		QEMU_TEST_INJECT_MASK=$${ZERO_TEST_INJECT_MASK:-0}

run-qemu-device-v1-regression:
	@ZERO_QEMU_TEST_PROFILE=device-v1-regression \
		ZERO_QEMU_REQUIRE_PHASE5_MARKER=1 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=5 ZERO_TEST_ITERATIONS=1 \
		ZERO_QEMU_REQUIRED_LOG='test: phase5 COM2 IRQ3 mediated lifecycle verified' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		ZERO_DEVICE_V1_REGRESSION=1 QEMU_TEST_PROFILE=device-v1-regression \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=1 QEMU_TEST_INJECT_MASK=0

run-qemu-fatal-stop:
	@$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=2147483648 \
		ZERO_QEMU_EXPECT_FATAL_STOP=1

run-qemu-partial-ap-fatal-stop:
	@ZERO_QEMU_FATAL_TRIGGER='test: triggering partial AP startup fatal-stop probe' \
		ZERO_QEMU_FATAL_PANIC='panic: test: injected partial AP startup failure' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=128 ZERO_QEMU_EXPECT_FATAL_STOP=1

run-qemu-ahci-quiesce-fatal-stop:
	@ZERO_QEMU_FATAL_TRIGGER='ahci-test: injecting persistent skipped-device quiesce failure' \
		ZERO_QEMU_FATAL_PANIC='panic: ahci: rollback could not quiesce DMA' \
		ZERO_QEMU_REQUIRE_FATAL_ACK=0 \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		ZERO_DEVICE_V1_REGRESSION=0 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=256 ZERO_QEMU_EXPECT_FATAL_STOP=1

run-unittest: run-registry-backend-host-test run-registry-actor-host-test \
		$(OBJ_DIR)/unittest
	@echo "  UNITTEST $(abspath $(OBJ_DIR)/unittest)"
	@./$(OBJ_DIR)/unittest

run-device-v1-regression-unittest:
	@$(MAKE) run-device-v1-regression-unittest-variant \
		QEMU_INTEGRATION_TEST=1 ZERO_DEVICE_V1_REGRESSION=1

run-device-v1-regression-unittest-variant: \
		$(OBJ_DIR)/device-v1-regression-unittest
	@echo "  V1-UNITTEST $(abspath $(OBJ_DIR)/device-v1-regression-unittest)"
	@./$(OBJ_DIR)/device-v1-regression-unittest

.PHONY: check-clean-tree check-repository-static check-abi-namespace \
	check-early-direct-map-source \
	check-ap-fatal-entry-source \
	check-interrupt-lifecycle-source \
	check-integration-vector-budget \
	check-efi-relocator-source \
	check-production-profile-source \
	check-device-v1-source-manifest check-active-device-integration-source \
	check-active-wait-operation-source \
	check-compile-commands check-diff check-shell-syntax \
	check-scaffold check-test-manifest-source \
	check-integration-catalog \
	check-public-headers \
	check-repository-layout \
	check-no-generated-source-artifacts \
	check-lto check-release-artifacts \
	check-kernel-service-isolation \
	check-production-init \
	check-integration-artifacts check-integration-artifacts-release-toolchains \
	check-integration-artifacts-variant check-active-device-integration-artifacts \
	check-active-device-integration-artifacts-variant \
	check-device-v1-regression-artifacts \
	check-device-v1-regression-artifacts-variant \
	run-production-ready-smoke run-production-generic-ready-smoke \
	run-production-dmar-topology-smoke \
	run-production-q35-acceptance-smoke run-production-q35-adapter-regression \
	check-efi-reproducible build-matrix run-registry-backend-host-test \
	run-registry-actor-host-test \
	run-supervisor-backend-host-test release-guest-gate \
	check-gdbinit release-interleaving-gate release-error-injection-gate \
	phase4-fault-gate \
	release-xapic-gate run-qemu-ap-startup-gate release-fatal-stop-gate \
	release-partial-ap-fatal-stop-gate release-topology-gate \
	run-qemu-relocation-gate run-qemu-relocation-gate-variant \
	run-qemu-clang-relocation-gate run-qemu-clang-integration \
	milestone-snapshot run-production-ready-smoke \
	run-production-efi-ready-smoke run-qemu-integration \
	run-qemu-waitset-infrastructure \
	run-qemu-fatal-stop run-qemu-partial-ap-fatal-stop \
	run-qemu-ahci-quiesce-fatal-stop \
	run-qemu-integration-variant run-qemu-active-device-integration \
	run-qemu-endpoint-integration \
	run-qemu-device-v1-regression \
	run-unittest run-device-v1-regression-unittest \
	run-device-v1-regression-unittest-variant $(OBJ_DIR)/unittest \
	$(OBJ_DIR)/device-v1-regression-unittest

# Release prerequisites share generated variants for some runtime-only CPU
# modes. Keep the authoritative aggregate serial when invoked with `make -j`.
.NOTPARALLEL: milestone-snapshot
