#!/bin/sh
set -eu

tmp=${TMPDIR:-/tmp}/zero-phase4-fault-gate.$$
trap 'rm -f "$tmp"' EXIT HUP INT TERM

makeflags_short=${MAKEFLAGS%% *}
case $makeflags_short in
	*n*) exit 0 ;;
esac
make_cmd=$(sh scripts/resolve-make-command.sh)
if "$make_cmd" run-unittest > "$tmp" 2>&1; then
	make_status=0
else
	make_status=$?
fi
tee < "$tmp"
if [ "$make_status" -ne 0 ]; then
	exit "$make_status"
fi
grep -Fq 'phase4-fault-gate: host hook_hits=fff expected=fff PASS' "$tmp"

ZERO_QEMU_ACCEL=tcg ZERO_QEMU_CPU=max ZERO_QEMU_SMP=4 \
	ZERO_QEMU_TIMEOUT=120 ZERO_TEST_SEED=424242 ZERO_TEST_ITERATIONS=1 \
	ZERO_TEST_INJECT_MASK=0 ZERO_QEMU_REQUIRE_NO_SKIPS=1 \
	ZERO_QEMU_REQUIRED_LOG='phase4-fault-gate: qemu hook_hits=3ff expected=3ff PASS' \
	"$make_cmd" BUILD_MODE=release run-qemu-integration

"$make_cmd" BUILD_MODE=release all check-release-artifacts

printf '%s\n' 'phase4-fault-gate: target/host/QEMU/production-isolation PASS'
