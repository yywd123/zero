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
		 tools/scaffold/integration_manifest.py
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
		ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY=$${ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY:-0} \
		ZERO_BUILD_DESCRIBE='$(GIT_DESCRIBE)' \
		ZERO_BUILD_TRIPLE='$(BUILD_TRIPLE)' \
		ZERO_BUILD_TOOLCHAIN='$(TOOLCHAIN_ID)' \
		ZERO_BUILD_MODE='$(BUILD_MODE)' \
		ZERO_SYMBOL_PATH='$(OBJ_DIR)/libzero.so' \
		python3 tools/scaffold/production_runner.py "$(OVMF_PATH)" \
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
	@./scaffold debug host-registry-backend

run-registry-actor-host-test:
	@./scaffold debug host-registry-actor

run-qemu-ap-startup-gate:
	@set -eu; \
		if [ ! -r /dev/kvm ] || [ ! -w /dev/kvm ]; then \
			printf 'AP startup Gate requires readable and writable /dev/kvm\n' >&2; \
			exit 1; \
		fi; \
		for config in 'tcg|max|2' 'kvm|max|2' 'kvm|max|4' 'kvm|max,-x2apic|2'; do \
			accel=$${config%%|*}; rest=$${config#*|}; cpu=$${rest%%|*}; smp=$${rest#*|}; \
			printf 'AP startup Gate: accel=%s cpu=%s smp=%s\n' "$$accel" "$$cpu" "$$smp"; \
			./scaffold debug qemu-active-device --accel "$$accel" --cpu "$$cpu" \
				--smp "$$smp" --qemu-timeout 60; \
		done

run-qemu-integration:
	@./scaffold debug qemu-integration

run-qemu-active-device-integration:
	@./scaffold debug qemu-active-device

run-qemu-endpoint-integration:
	@./scaffold debug qemu-endpoint

run-qemu-wait-operation-integration:
	@./scaffold debug qemu-wait-operation

run-qemu-waitset-infrastructure:
	@./scaffold debug qemu-phase6-waitset

run-qemu-phase6-waitset: run-qemu-waitset-infrastructure

run-qemu-call-completion-integration:
	@./scaffold debug qemu-phase6-call-completion

run-qemu-fatal-stop:
	@./scaffold debug qemu-fatal-stop

run-qemu-partial-ap-fatal-stop:
	@./scaffold debug qemu-partial-ap-fatal-stop

run-unittest: $(OBJ_DIR)/unittest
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
	run-qemu-active-device-integration \
	run-qemu-endpoint-integration \
	run-unittest $(OBJ_DIR)/unittest
