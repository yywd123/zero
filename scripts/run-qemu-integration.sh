#!/bin/sh
set -u

ovmf_path=${1:-./OVMF_CODE_4M.fd}
esp_dir=${2:-output/esp/x86_64}
if ! command -v socat >/dev/null 2>&1; then
	printf 'QEMU integration requires socat for bounded QMP shutdown\n' >&2
	exit 1
fi
run_dir=$(mktemp -d /tmp/zero-qemu.XXXXXX) || exit 1
serial_log="$run_dir/serial.log"
qmp_socket="$run_dir/qmp.sock"
timeout_marker="$run_dir/host-timeout"
qemu_smp=${ZERO_QEMU_SMP:-4}
qemu_cpu=${ZERO_QEMU_CPU:-max}
qemu_accel=${ZERO_QEMU_ACCEL:-tcg}
test_iterations=${ZERO_TEST_ITERATIONS:-100}
case $qemu_smp in
	''|*[!0-9]*|0) printf 'ZERO_QEMU_SMP must be a positive integer\n' >&2; exit 1 ;;
esac
case $test_iterations in
	''|*[!0-9]*|0) printf 'ZERO_TEST_ITERATIONS must be a positive integer\n' >&2; exit 1 ;;
esac
case $qemu_accel in
	tcg|kvm) ;;
	*) printf 'ZERO_QEMU_ACCEL must be tcg or kvm\n' >&2; exit 1 ;;
esac
if [ "$qemu_accel" = kvm ] && [ ! -r /dev/kvm -o ! -w /dev/kvm ]; then
	printf 'ZERO_QEMU_ACCEL=kvm requires readable and writable /dev/kvm\n' >&2
	exit 1
fi
# Scale the host watchdog with work and topology.  The in-guest watchdog still
# catches a stuck individual case; this deadline only bounds the whole VM.
if [ -n "${ZERO_QEMU_TIMEOUT:-}" ]; then
	qemu_timeout=$ZERO_QEMU_TIMEOUT
else
	qemu_timeout=$((30 + test_iterations * 4 / qemu_smp))
fi
case $qemu_timeout in
	''|*[!0-9]*|0) printf 'ZERO_QEMU_TIMEOUT must be a positive integer\n' >&2; exit 1 ;;
esac

qemu_pid=
watchdog_pid=
cleanup() {
	if [ -n "$watchdog_pid" ]; then
		kill "$watchdog_pid" 2>/dev/null || true
		wait "$watchdog_pid" 2>/dev/null || true
	fi
	if [ -n "$qemu_pid" ] && kill -0 "$qemu_pid" 2>/dev/null; then
		kill "$qemu_pid" 2>/dev/null || true
		cleanup_grace=0
		while kill -0 "$qemu_pid" 2>/dev/null \
				&& [ "$cleanup_grace" -lt 2 ]; do
			sleep 1
			cleanup_grace=$((cleanup_grace + 1))
		done
		if kill -0 "$qemu_pid" 2>/dev/null; then
			kill -KILL "$qemu_pid" 2>/dev/null || true
		fi
		wait "$qemu_pid" 2>/dev/null || true
	fi
	rm -rf -- "$run_dir"
}
trap cleanup EXIT HUP INT TERM

printf 'QEMU integration: accel=%s cpu=%s smp=%s iterations=%s timeout=%ss\n' \
	"$qemu_accel" "$qemu_cpu" "$qemu_smp" "$test_iterations" "$qemu_timeout"
qemu-system-x86_64 \
	-drive "if=pflash,format=raw,unit=0,readonly=on,file=$ovmf_path" \
	-drive "file=fat:rw:$esp_dir,format=raw" \
	-machine "q35,accel=$qemu_accel" -net none -smp "$qemu_smp" -display none -monitor none -no-reboot \
	-cpu "$qemu_cpu" \
	-chardev "file,id=serial0,path=$serial_log" -serial chardev:serial0 \
	-device isa-debug-exit,iobase=0xf4,iosize=0x04 \
	-qmp "unix:$qmp_socket,server=on,wait=off" &
qemu_pid=$!

(
	sleep "$qemu_timeout"
	: > "$timeout_marker"
	if [ -S "$qmp_socket" ]; then
		{
			printf '%s\n' '{"execute":"qmp_capabilities"}'
			printf '%s\n' '{"execute":"quit"}'
		} | socat -T 2 - "UNIX-CONNECT:$qmp_socket" >/dev/null 2>&1 || true
	fi

	# QMP 是正常退出路径；若 QEMU/QMP 已损坏，最终仍必须有界终止子进程。
	grace=0
	while kill -0 "$qemu_pid" 2>/dev/null && [ "$grace" -lt 5 ]; do
		sleep 1
		grace=$((grace + 1))
	done
	if kill -0 "$qemu_pid" 2>/dev/null; then
		kill "$qemu_pid" 2>/dev/null || true
		sleep 2
		if kill -0 "$qemu_pid" 2>/dev/null; then
			kill -KILL "$qemu_pid" 2>/dev/null || true
		fi
	fi
) &
watchdog_pid=$!

wait "$qemu_pid"
qemu_status=$?
kill "$watchdog_pid" 2>/dev/null || true
wait "$watchdog_pid" 2>/dev/null || true
watchdog_pid=

if [ -f "$serial_log" ]; then
	tee < "$serial_log"
fi

if [ -f "$timeout_marker" ]; then
	printf 'QEMU integration timed out after %ss: log=%s\n' \
		"$qemu_timeout" "$serial_log (printed above; temporary directory cleaned)" >&2
	exit 1
fi
if [ "${ZERO_QEMU_EXPECT_FATAL_STOP:-0}" = 1 ]; then
	fatal_trigger=${ZERO_QEMU_FATAL_TRIGGER:-test: triggering fatal-stop probe}
	fatal_panic=${ZERO_QEMU_FATAL_PANIC:-panic: test: fatal-stop probe}
	if [ "$qemu_status" -ne 7 ]; then
		printf 'QEMU fatal-stop probe returned status=%s (expected 7)\n' \
			"$qemu_status" >&2
		exit 1
	fi
	if ! grep -Fq "$fatal_trigger" "$serial_log" \
			|| ! grep -Fq "$fatal_panic" "$serial_log"; then
		printf 'QEMU fatal-stop probe did not reach the controlled panic\n' >&2
		exit 1
	fi
	if grep -q 'fatal-stop incomplete' "$serial_log"; then
		printf 'QEMU fatal-stop probe did not stop every started remote CPU\n' >&2
		exit 1
	fi
	if [ "${ZERO_QEMU_REQUIRE_FATAL_ACK:-1}" = 1 ] && ! grep -Fq \
			'fatal-stop complete: all started remote CPUs acknowledged' \
			"$serial_log"; then
		printf 'QEMU fatal-stop probe has no positive remote ACK evidence\n' >&2
		exit 1
	fi
	exit 0
fi
if [ "$qemu_status" -ne 1 ]; then
	printf 'QEMU integration returned unexpected debug-exit status=%s (expected 1)\n' \
		"$qemu_status" >&2
	exit 1
fi
if grep -q 'test: complete.*PASS' "$serial_log"; then
	if [ "${ZERO_QEMU_REQUIRE_NO_SKIPS:-0}" = 1 ] \
			&& ! grep -q 'test: complete.*skipped=0 .*PASS' "$serial_log"; then
		printf 'QEMU integration completed with skipped tests\n' >&2
		exit 1
	fi
	if [ "${ZERO_QEMU_REQUIRE_SKIPS:-0}" = 1 ] \
			&& grep -q 'test: complete.*skipped=0 .*PASS' "$serial_log"; then
		printf 'QEMU integration expected explicit topology skips but recorded none\n' >&2
		exit 1
	fi
	if [ -n "${ZERO_QEMU_EXPECTED_SKIP_NAMES:-}" ]; then
		expected_skips="$run_dir/expected-skips"
		actual_skips="$run_dir/actual-skips"
		printf '%s\n' "$ZERO_QEMU_EXPECTED_SKIP_NAMES" | tr ',' '\n' \
			| awk '{ printf "  [SKIP] iter=0 test=%s min_cpus=2 online_cpus=1\n", $0 }' \
			| sort > "$expected_skips"
		tr -d '\r' < "$serial_log" \
			| awk '/^  \[SKIP\] / { print }' | sort > "$actual_skips"
		if ! cmp -s "$expected_skips" "$actual_skips"; then
			printf 'QEMU integration topology skip names/count do not match expectation\n' >&2
			printf 'expected skips:\n' >&2
			tee < "$expected_skips" >&2
			printf 'actual skips:\n' >&2
			tee < "$actual_skips" >&2
			exit 1
		fi
	fi
	if [ -n "${ZERO_QEMU_REQUIRED_LOG:-}" ] \
			&& ! grep -Fq "$ZERO_QEMU_REQUIRED_LOG" "$serial_log"; then
		printf 'QEMU integration did not exercise required path: %s\n' \
			"$ZERO_QEMU_REQUIRED_LOG" >&2
		exit 1
	fi
	exit 0
fi
printf 'QEMU integration failed: host status=%s, log=%s\n' \
	"$qemu_status" "$serial_log (printed above; temporary directory cleaned)" >&2
exit 1
