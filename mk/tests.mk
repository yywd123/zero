ifeq ($(QEMU_INTEGRATION_TEST),1)
override QEMU_EXTRA_ARGS += -device isa-debug-exit,iobase=0xf4,iosize=0x04
endif

UNITTEST_SRCS := $(call find_files,unittests,,".*\.c$$")
UNITTEST_SRCS += src/integration/manifest.c
UNITTEST_SRCS += src/integration/user/smoke_supervisor_plan.c
UNITTEST_CFLAGS := -std=c23 -g -Wall -Wextra -Werror -pthread
UNITTEST_CFLAGS += -DZERO_HOST_TEST -DARCH=\"$(ARCH)\" -DBUILD_TRIPLE=\"$(BUILD_TRIPLE)\"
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

check-clean-tree:
	@sh scripts/check-clean-tree.sh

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
		-type f -name '*.bin' -print); \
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
		"$(BUILD_MODE)" "$(CC)" "$(CXX)"

check-active-device-integration-artifacts:
	@$(MAKE) check-active-device-integration-artifacts-variant \
		QEMU_INTEGRATION_TEST=1 QEMU_TEST_PROFILE=active-device-only \
		QEMU_TEST_ITERATIONS=1 BUILD_MODE=release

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

run-production-q35-adapter-regression:
	@ZERO_PRODUCTION_ADAPTER_REGRESSION=1 $(MAKE) \
		PRODUCTION_INIT_PROFILE=q35-acceptance PRODUCTION_ADAPTER_INJECT_MASK=7 \
		run-production-ready-smoke

run-production-efi-ready-smoke: run-production-ready-smoke

check-efi-reproducible: $(OBJ_DIR)/libzero.so $(OBJ_DIR)/zero.efi
	@sh scripts/check-efi-reproducible.sh "$(OBJCOPY)" \
		"$(OBJ_DIR)/libzero.so" "$(OBJ_DIR)/zero.efi" \
		"$(SOURCE_DATE_EPOCH)"

check-gdbinit: .gdbinit
	@grep -Fqx 'add-symbol-file $(realpath $(OBJ_DIR)/libzero.so) -o $$arg0' .gdbinit
	@echo "GDB variant gate: $(realpath $(OBJ_DIR)/libzero.so)"

run-registry-backend-host-test:
	@sh scripts/test-registry-backend.sh

run-registry-actor-host-test:
	@sh scripts/test-registry-actor.sh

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

run-qemu-integration:
	@ZERO_QEMU_TEST_PROFILE=active \
		ZERO_QEMU_REQUIRED_LOG='test: active epoch1 owner-death cleanup verified' \
		ZERO_QEMU_EXPECTED_TEST_COUNT=54 \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=active \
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
		ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=3 ZERO_TEST_ITERATIONS=1 \
		ZERO_QEMU_REQUIRED_LOG='test: active epoch1 owner-death cleanup verified' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=active-device-only \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=0

run-qemu-endpoint-integration:
	@ZERO_QEMU_TEST_PROFILE=endpoint-only \
		ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=2 ZERO_TEST_ITERATIONS=1 \
		ZERO_QEMU_REQUIRED_LOG='test: complete iterations=1 executed=2 skipped=0 failures=0' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=endpoint-only \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=0

run-qemu-wait-operation-integration:
	@ZERO_QEMU_TEST_PROFILE=wait-operation-only \
		ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=2 \
		ZERO_QEMU_REQUIRED_LOG='test: complete iterations=' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=wait-operation-only \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-30} \
		QEMU_TEST_INJECT_MASK=0

run-qemu-waitset-infrastructure:
	@ZERO_QEMU_TEST_PROFILE=phase6-waitset \
		ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=6 \
		ZERO_QEMU_REQUIRED_LOG='test: phase6 waitset blocked thread death verified' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=phase6-waitset \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-1} \
		QEMU_TEST_INJECT_MASK=$${ZERO_TEST_INJECT_MASK:-0}

run-qemu-phase6-waitset: run-qemu-waitset-infrastructure

run-qemu-call-completion-integration:
	@ZERO_QEMU_TEST_PROFILE=phase6-call-completion \
		ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
		ZERO_QEMU_EXPECTED_TEST_COUNT=2 \
		ZERO_QEMU_REQUIRED_LOG='test: phase6 public call ABI verified' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_PROFILE=phase6-call-completion \
		QEMU_TEST_SEED=$${ZERO_TEST_SEED:-1} \
		QEMU_TEST_ITERATIONS=$${ZERO_TEST_ITERATIONS:-1} \
		QEMU_TEST_INJECT_MASK=$${ZERO_TEST_INJECT_MASK:-0}

run-qemu-fatal-stop:
	@$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=2147483648 \
		ZERO_QEMU_EXPECT_FATAL_STOP=1 ZERO_QEMU_EXPECTED_FATAL_TARGETS=3

run-qemu-partial-ap-fatal-stop:
	@ZERO_QEMU_FATAL_TRIGGER='test: triggering partial AP startup fatal-stop probe' \
		ZERO_QEMU_FATAL_PANIC='panic: test: injected partial AP startup failure' \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=128 ZERO_QEMU_EXPECT_FATAL_STOP=1 \
		ZERO_QEMU_EXPECTED_FATAL_TARGETS=1

run-qemu-ahci-quiesce-fatal-stop:
	@ZERO_QEMU_FATAL_TRIGGER='ahci-test: injecting persistent skipped-device quiesce failure' \
		ZERO_QEMU_FATAL_PANIC='panic: ahci: rollback could not quiesce DMA' \
		ZERO_QEMU_REQUIRE_FATAL_ACK=0 \
		$(MAKE) run-qemu-integration-variant QEMU_INTEGRATION_TEST=1 \
		QEMU_TEST_SEED=1 QEMU_TEST_ITERATIONS=1 \
		QEMU_TEST_INJECT_MASK=256 ZERO_QEMU_EXPECT_FATAL_STOP=1

run-unittest: run-registry-backend-host-test run-registry-actor-host-test \
		$(OBJ_DIR)/unittest
	@echo "  UNITTEST $(abspath $(OBJ_DIR)/unittest)"
	@./$(OBJ_DIR)/unittest

.PHONY: check-clean-tree check-abi-namespace \
	check-early-direct-map-source \
	check-ap-fatal-entry-source \
	check-interrupt-lifecycle-source \
	check-integration-vector-budget \
	check-efi-relocator-source \
	check-production-profile-source \
	check-active-device-integration-source \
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
	check-integration-artifacts-variant check-active-device-integration-artifacts \
	check-active-device-integration-artifacts-variant \
	run-production-ready-smoke run-production-generic-ready-smoke \
	run-production-dmar-topology-smoke \
	run-production-q35-adapter-regression \
	check-efi-reproducible run-registry-backend-host-test \
	run-registry-actor-host-test \
	check-gdbinit run-qemu-ap-startup-gate \
	run-production-efi-ready-smoke run-qemu-integration \
	run-qemu-waitset-infrastructure \
	run-qemu-fatal-stop run-qemu-partial-ap-fatal-stop \
	run-qemu-ahci-quiesce-fatal-stop \
	run-qemu-integration-variant run-qemu-active-device-integration \
	run-qemu-endpoint-integration \
	run-unittest $(OBJ_DIR)/unittest
