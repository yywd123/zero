#!/bin/sh
set -eu

# These are error-return/timeout injections, not scheduler interleaving noise.
# Run them separately because an earlier AHCI allocation failure intentionally
# prevents later command stages from being reached.
run_fault() {
	mask=$1
	marker=$2
	printf 'error injection gate: mask=%s marker=%s\n' "$mask" "$marker"
	ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=120 \
	ZERO_TEST_SEED=2718281828 ZERO_TEST_ITERATIONS=1 \
	ZERO_TEST_INJECT_MASK="$mask" ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
	ZERO_QEMU_REQUIRED_LOG="$marker" \
		make BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-integration
}

run_fault 8 'ahci-test: injecting command-table allocation failure'
run_fault 16 'ahci-test: injecting IDENTIFY allocation failure'
run_fault 32 'ahci-test: injecting timeout after PxCI publish'

printf '%s\n' 'error injection gate: mask=256 expected persistent quiesce fatal-stop'
ZERO_QEMU_SMP=4 ZERO_QEMU_CPU=max ZERO_QEMU_TIMEOUT=30 \
ZERO_QEMU_REQUIRE_FATAL_ACK=0 \
ZERO_QEMU_FATAL_TRIGGER='ahci-test: injecting persistent skipped-device quiesce failure' \
ZERO_QEMU_FATAL_PANIC='panic: ahci: rollback could not quiesce DMA' \
	make BUILD_MODE=release ZERO_QEMU_ACCEL=tcg run-qemu-ahci-quiesce-fatal-stop
