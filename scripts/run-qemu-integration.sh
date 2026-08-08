#!/bin/sh
set -u

. ./scripts/boot-dump.sh

ovmf_path=${1:-./OVMF_CODE_4M.fd}
esp_dir=${2:-output/esp/x86_64}
efi_path=${4:-}
if [ "$#" -gt 4 ]; then
	printf 'usage: %s [OVMF_PATH] [ESP_DIR] [EXPECTED_TEST_COUNT] [EFI_PATH]\n' "$0" >&2
	exit 2
fi
for required_tool in socat truncate mkfs.vfat mcopy; do
	if ! command -v "$required_tool" >/dev/null 2>&1; then
		printf 'QEMU integration requires host tool: %s\n' "$required_tool" >&2
		exit 1
	fi
done
qemu_smp=${ZERO_QEMU_SMP:-4}
qemu_cpu=${ZERO_QEMU_CPU:-max}
qemu_accel=${ZERO_QEMU_ACCEL:-tcg}
test_iterations=${ZERO_TEST_ITERATIONS:-100}
test_seed=${ZERO_TEST_SEED:-1}
test_inject=${ZERO_TEST_INJECT_MASK:-0}
expected_test_count=${3:-${ZERO_QEMU_EXPECTED_TEST_COUNT:-54}}
test_profile=${ZERO_QEMU_TEST_PROFILE:-active}
case $qemu_smp in
	''|*[!0-9]*|0) printf 'ZERO_QEMU_SMP must be a positive integer\n' >&2; exit 1 ;;
esac
if [ "${#qemu_smp}" -gt 3 ] || [ "$qemu_smp" -gt 256 ]; then
	printf 'ZERO_QEMU_SMP must be in [1, 256]\n' >&2
	exit 1
fi
case $test_iterations in
	''|*[!0-9]*|0) printf 'ZERO_TEST_ITERATIONS must be a positive integer\n' >&2; exit 1 ;;
esac
case $test_seed in
	''|*[!0-9]*) printf 'ZERO_TEST_SEED must be a non-negative integer\n' >&2; exit 1 ;;
esac
case $test_inject in
	''|*[!0-9]*) printf 'ZERO_TEST_INJECT_MASK must be a non-negative integer\n' >&2; exit 1 ;;
esac
case $expected_test_count in
	''|*[!0-9]*|0) printf 'ZERO_QEMU_EXPECTED_TEST_COUNT must be a positive integer\n' >&2; exit 1 ;;
esac
if [ "${#expected_test_count}" -gt 6 ] || [ "$expected_test_count" -gt 100000 ]; then
	printf 'ZERO_QEMU_EXPECTED_TEST_COUNT must be in [1, 100000]\n' >&2
	exit 1
fi
case $qemu_accel in
	tcg|kvm) ;;
	*) printf 'ZERO_QEMU_ACCEL must be tcg or kvm\n' >&2; exit 1 ;;
esac
source_esp_dir=$esp_dir
source_manifest_path="$source_esp_dir/efi/zero/test.mf"
source_payload_path="$source_esp_dir/efi/zero/ring3.bin"
if [ ! -f "$source_manifest_path" ] || [ ! -f "$source_payload_path" ]; then
	printf 'QEMU integration manifest or payload is missing: %s %s\n' \
		"$source_manifest_path" "$source_payload_path" >&2
	exit 1
fi
source_manifest_hash=$(sha256sum "$source_manifest_path" | cut -d ' ' -f 1)
source_payload_hash=$(sha256sum "$source_payload_path" | cut -d ' ' -f 1)
run_dir=$(mktemp -d /tmp/zero-qemu.XXXXXX) || exit 1
trap 'rm -rf -- "$run_dir"' EXIT
esp_dir="$run_dir/esp"
if ! mkdir -p -- "$esp_dir" || ! cp -a -- "$source_esp_dir/." "$esp_dir/"; then
	printf 'QEMU integration could not create an immutable ESP snapshot\n' >&2
	exit 1
fi
esp_efi="$esp_dir/efi/boot/bootx64.efi"
manifest_path="$esp_dir/efi/zero/test.mf"
payload_path="$esp_dir/efi/zero/ring3.bin"
manifest_hash=$(sha256sum "$manifest_path" | cut -d ' ' -f 1)
payload_hash=$(sha256sum "$payload_path" | cut -d ' ' -f 1)
if [ "$manifest_hash" != "$source_manifest_hash" ] \
		|| [ "$payload_hash" != "$source_payload_hash" ]; then
	printf 'QEMU integration private ESP snapshot identity mismatch\n' >&2
	exit 1
fi
if [ "$(sha256sum "$source_manifest_path" | cut -d ' ' -f 1)" \
		!= "$source_manifest_hash" ] \
		|| [ "$(sha256sum "$source_payload_path" | cut -d ' ' -f 1)" \
		!= "$source_payload_hash" ]; then
	printf 'QEMU integration source ESP changed while snapshotting\n' >&2
	exit 1
fi
export ZERO_TEST_MANIFEST_SHA256=$manifest_hash
export ZERO_TEST_PAYLOAD_SHA256=$payload_hash
manifest_values=$(python3 scripts/read-integration-test-manifest.py \
	"$manifest_path" "$payload_path") || exit 1
set -- $manifest_values
test_iterations=$1
test_seed=$2
test_inject=$3
test_profile=$4
payload_id=$5
payload_size=$6
declared_payload_hash=$7
if [ "$payload_id" != ring3-smoke-flat-v1 ] \
		|| [ "$declared_payload_hash" != "$payload_hash" ] \
		|| [ "$(wc -c < "$payload_path")" -ne "$payload_size" ]; then
	printf 'QEMU integration runtime payload identity mismatch\n' >&2
	exit 1
fi
esp_image="$run_dir/esp.img"
if ! truncate -s 64M "$esp_image" \
		|| ! mkfs.vfat -F 32 -n ZEROESP "$esp_image" >/dev/null \
		|| ! mcopy -s -i "$esp_image" "$esp_dir/efi" ::/; then
	printf 'QEMU integration could not create the read-only ESP image\n' >&2
	exit 1
fi
image_verify_dir="$run_dir/image-verify"
if ! mkdir "$image_verify_dir" \
		|| ! mcopy -i "$esp_image" ::/efi/zero/test.mf \
			"$image_verify_dir/test.mf" \
		|| ! mcopy -i "$esp_image" ::/efi/zero/ring3.bin \
			"$image_verify_dir/ring3.bin" \
		|| [ "$(sha256sum "$image_verify_dir/test.mf" | cut -d ' ' -f 1)" \
			!= "$manifest_hash" ] \
		|| [ "$(sha256sum "$image_verify_dir/ring3.bin" | cut -d ' ' -f 1)" \
			!= "$payload_hash" ] \
		|| [ "$(sha256sum "$manifest_path" | cut -d ' ' -f 1)" \
			!= "$manifest_hash" ] \
		|| [ "$(sha256sum "$payload_path" | cut -d ' ' -f 1)" \
			!= "$payload_hash" ] \
		|| [ "$(sha256sum "$source_manifest_path" | cut -d ' ' -f 1)" \
			!= "$source_manifest_hash" ] \
		|| [ "$(sha256sum "$source_payload_path" | cut -d ' ' -f 1)" \
			!= "$source_payload_hash" ] \
		|| ! chmod 0444 "$esp_image"; then
	printf 'QEMU integration ESP image identity verification failed\n' >&2
	exit 1
fi
esp_image_hash=$(sha256sum "$esp_image" | cut -d ' ' -f 1)
export ZERO_TEST_ESP_IMAGE_SHA256=$esp_image_hash
export ZERO_TEST_ITERATIONS=$test_iterations
export ZERO_TEST_SEED=$test_seed
export ZERO_TEST_INJECT_MASK=$test_inject
export ZERO_QEMU_TEST_PROFILE=$test_profile
if [ -n "$efi_path" ]; then
	if [ ! -f "$efi_path" ] || [ ! -f "$esp_efi" ]; then
		printf 'QEMU integration EFI identity input is missing: %s or %s\n' \
			"$efi_path" "$esp_efi" >&2
		exit 1
	fi
	efi_hash=$(sha256sum "$efi_path" | cut -d ' ' -f 1)
	esp_hash=$(sha256sum "$esp_efi" | cut -d ' ' -f 1)
	if [ "$efi_hash" != "$esp_hash" ]; then
		printf 'QEMU integration EFI identity mismatch: %s=%s %s=%s\n' \
			"$efi_path" "$efi_hash" "$esp_efi" "$esp_hash" >&2
		exit 1
	fi
fi
if [ "$qemu_accel" = kvm ] && [ ! -r /dev/kvm -o ! -w /dev/kvm ]; then
	printf 'ZERO_QEMU_ACCEL=kvm requires readable and writable /dev/kvm\n' >&2
	exit 1
fi
# Scale the whole-VM watchdog from the historical 30-test budget.  Keep that
# budget as a floor for focused profiles; in-guest per-test deadlines remain
# unchanged.
if [ -n "${ZERO_QEMU_TIMEOUT:-}" ]; then
	qemu_timeout=$ZERO_QEMU_TIMEOUT
else
	budget_test_count=$expected_test_count
	if [ "$budget_test_count" -lt 30 ]; then
		budget_test_count=30
	fi
	timeout_numerator=$((test_iterations * 4 * budget_test_count))
	timeout_denominator=$((30 * qemu_smp))
	qemu_timeout=$((30 + \
		(timeout_numerator + timeout_denominator - 1) / timeout_denominator))
fi
case $qemu_timeout in
	''|*[!0-9]*|0) printf 'ZERO_QEMU_TIMEOUT must be a positive integer\n' >&2; exit 1 ;;
esac
if [ "${#qemu_timeout}" -gt 10 ] || [ "$qemu_timeout" -gt 2147483647 ]; then
	printf 'ZERO_QEMU_TIMEOUT must be in [1, 2147483647]\n' >&2
	exit 1
fi

serial_log="$run_dir/serial.log"
qmp_socket="$run_dir/qmp.sock"
timeout_marker="$run_dir/host-timeout"
qemu_pid=
watchdog_pid=
force_preserve=0
interrupted() {
	force_preserve=1
	exit 130
}
cleanup() {
	cleanup_status=$?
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
	printf 'runner_exit_status=%s\n' "$cleanup_status" >> "$run_dir/runner-terminal.txt"
	if [ -n "${ZERO_QEMU_RECEIPT_DIR:-}" ]; then
		mkdir -p -- "$ZERO_QEMU_RECEIPT_DIR"
		rm -f -- "$ZERO_QEMU_RECEIPT_DIR/receipt-complete"
		if cp -- "$run_dir/runner-receipt.txt" "$ZERO_QEMU_RECEIPT_DIR/.runner-receipt.txt.$$" \
				&& cp -- "$run_dir/runner-terminal.txt" "$ZERO_QEMU_RECEIPT_DIR/.runner-terminal.txt.$$" \
				&& mv -- "$ZERO_QEMU_RECEIPT_DIR/.runner-receipt.txt.$$" \
					"$ZERO_QEMU_RECEIPT_DIR/runner-receipt.txt" \
				&& mv -- "$ZERO_QEMU_RECEIPT_DIR/.runner-terminal.txt.$$" \
					"$ZERO_QEMU_RECEIPT_DIR/runner-terminal.txt"; then
			: > "$ZERO_QEMU_RECEIPT_DIR/receipt-complete"
		else
			printf 'QEMU integration could not publish runner receipt: %s\n' \
				"$ZERO_QEMU_RECEIPT_DIR" >&2
		fi
	fi
	if { [ "$cleanup_status" -ne 0 ] || [ "$force_preserve" -eq 1 ]; } \
			&& [ -n "${ZERO_QEMU_PRESERVE_DIR:-}" ]; then
		preserve_parent=$(dirname "$ZERO_QEMU_PRESERVE_DIR")
		preserve_tmp="$preserve_parent/.$(basename "$ZERO_QEMU_PRESERVE_DIR").tmp.$$"
		mkdir -p -- "$preserve_parent"
		if [ -e "$ZERO_QEMU_PRESERVE_DIR" ]; then
			printf 'QEMU integration evidence destination already exists: %s\n' "$ZERO_QEMU_PRESERVE_DIR" >&2
			return
		fi
		rm -rf -- "$preserve_tmp"
		if cp -a -- "$run_dir" "$preserve_tmp" \
				&& : > "$preserve_tmp/preservation-complete" \
				&& mv -- "$preserve_tmp" "$ZERO_QEMU_PRESERVE_DIR"; then
			printf 'QEMU integration failure evidence: %s\n' "$ZERO_QEMU_PRESERVE_DIR" >&2
			rm -rf -- "$run_dir"
		else
			printf 'QEMU integration could not publish failure evidence; source remains at %s\n' \
				"$run_dir" >&2
		fi
	else
		rm -rf -- "$run_dir"
	fi
}
trap cleanup EXIT
trap interrupted HUP INT TERM

{
	printf 'schema=scaffold.runner.v1\n'
	printf 'kind=integration\n'
	printf 'ovmf_path=%s\n' "$ovmf_path"
	printf 'ovmf_sha256=%s\n' "$(sha256sum "$ovmf_path" | cut -d ' ' -f 1)"
	printf 'efi_path=%s\n' "${efi_path:-$esp_efi}"
	printf 'efi_sha256=%s\n' "$(sha256sum "${efi_path:-$esp_efi}" | cut -d ' ' -f 1)"
	printf 'esp_efi_path=%s\n' "$esp_efi"
	printf 'esp_efi_sha256=%s\n' "$(sha256sum "$esp_efi" | cut -d ' ' -f 1)"
	printf 'manifest_source_path=%s\n' "$source_manifest_path"
	printf 'manifest_source_sha256=%s\n' "$source_manifest_hash"
	printf 'manifest_path=%s\nmanifest_sha256=%s\n' "$manifest_path" "$manifest_hash"
	printf 'payload_id=%s\npayload_size=%s\n' "$payload_id" "$payload_size"
	printf 'payload_source_path=%s\npayload_source_sha256=%s\n' \
		"$source_payload_path" "$source_payload_hash"
	printf 'payload_path=%s\npayload_sha256=%s\n' "$payload_path" "$payload_hash"
	printf 'esp_image_path=%s\nesp_image_sha256=%s\n' \
		"$esp_image" "$esp_image_hash"
	if [ -n "${ZERO_SYMBOL_PATH:-}" ] && [ -f "$ZERO_SYMBOL_PATH" ]; then
		printf 'symbol_path=%s\n' "$ZERO_SYMBOL_PATH"
		printf 'symbol_sha256=%s\n' "$(sha256sum "$ZERO_SYMBOL_PATH" | cut -d ' ' -f 1)"
	fi
	printf 'qemu_version=%s\n' "$(qemu-system-x86_64 --version | awk 'NR == 1 { print; exit }')"
	printf 'qemu_accel=%s\nqemu_cpu=%s\nqemu_smp=%s\n' "$qemu_accel" "$qemu_cpu" "$qemu_smp"
	printf 'timeout_seconds=%s\nprofile=%s\n' "$qemu_timeout" "$test_profile"
	printf 'seed=%s\niterations=%s\ninject=%s\n' "$test_seed" "$test_iterations" "$test_inject"
} > "$run_dir/runner-receipt.txt"

printf 'QEMU integration: accel=%s cpu=%s smp=%s iterations=%s timeout=%ss\n' \
	"$qemu_accel" "$qemu_cpu" "$qemu_smp" "$test_iterations" "$qemu_timeout"
printf 'QEMU integration profile: %s expected_tests_per_iteration=%s\n' \
	"$test_profile" "$expected_test_count"
boot_dump_emit integration "$ovmf_path" "${efi_path:-$esp_efi}" \
	"$test_profile"
qemu-system-x86_64 \
	-drive "if=pflash,format=raw,unit=0,readonly=on,file=$ovmf_path" \
	-drive "if=virtio,file=$esp_image,format=raw,readonly=on" \
	-machine "q35,accel=$qemu_accel" -vga std -net none -smp "$qemu_smp" -display none -monitor none -no-reboot \
	-cpu "$qemu_cpu" \
	-chardev "file,id=serial0,path=$serial_log" -serial chardev:serial0 \
	-chardev "null,id=serial1" -serial chardev:serial1 \
	-device isa-debug-exit,iobase=0xf4,iosize=0x04 \
	-qmp "unix:$qmp_socket,server=on,wait=off" &
qemu_pid=$!

(
	sleep "$qemu_timeout"
	if ! kill -0 "$qemu_pid" 2>/dev/null; then exit 0; fi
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
printf 'qemu_status=%s\n' "$qemu_status" >> "$run_dir/runner-terminal.txt"
kill "$watchdog_pid" 2>/dev/null || true
wait "$watchdog_pid" 2>/dev/null || true
watchdog_pid=

# Wait for two consecutive stable observations before parsing and publishing
# the authoritative serial file to the host console.
serial_size=-1
serial_stable=0
for serial_settle in 1 2 3 4 5; do
	current_size=$(wc -c < "$serial_log")
	if [ "$current_size" -eq "$serial_size" ]; then
		serial_stable=$((serial_stable + 1))
		if [ "$serial_stable" -eq 2 ]; then break; fi
	else
		serial_size=$current_size
		serial_stable=0
	fi
	sleep 1
done
final_manifest_hash=$(sha256sum "$manifest_path" | cut -d ' ' -f 1)
final_payload_hash=$(sha256sum "$payload_path" | cut -d ' ' -f 1)
final_esp_image_hash=$(sha256sum "$esp_image" | cut -d ' ' -f 1)
final_source_manifest_hash=$(sha256sum "$source_manifest_path" | cut -d ' ' -f 1)
final_source_payload_hash=$(sha256sum "$source_payload_path" | cut -d ' ' -f 1)
if [ "$final_manifest_hash" != "$manifest_hash" ] \
		|| [ "$final_payload_hash" != "$payload_hash" ] \
		|| [ "$final_esp_image_hash" != "$esp_image_hash" ] \
		|| [ "$final_source_manifest_hash" != "$source_manifest_hash" ] \
		|| [ "$final_source_payload_hash" != "$source_payload_hash" ]; then
	printf 'QEMU integration manifest or payload changed while the guest was running\n' >&2
	exit 1
fi
tee < "$serial_log"

if [ -f "$timeout_marker" ]; then
	printf 'exit_reason=timeout\n' >> "$run_dir/runner-terminal.txt"
	printf 'QEMU integration timed out after %ss: log=%s\n' \
		"$qemu_timeout" "$serial_log (streamed above)" >&2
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
			'fatal-stop complete:' \
			"$serial_log"; then
		printf 'QEMU fatal-stop probe has no positive remote ACK evidence\n' >&2
		exit 1
	fi
	printf 'exit_reason=controlled-fatal-pass\n' >> "$run_dir/runner-terminal.txt"
	exit 0
fi
guest_dump_begin=$(grep -c 'boot_dump.v1 guest.begin ' \
	"$serial_log" || true)
guest_dump_end=$(grep -c 'boot_dump.v1 guest.end' \
	"$serial_log" || true)
if [ "$guest_dump_begin" -ne 1 ] || [ "$guest_dump_end" -ne 1 ]; then
	printf 'QEMU integration requires one complete guest boot dump: begin=%s end=%s\n' \
		"$guest_dump_begin" "$guest_dump_end" >&2
	exit 1
fi
if [ "${ZERO_QEMU_REQUIRE_COMPLETE_TOPOLOGY:-0}" = 1 ]; then
	topology=$(tr -d '\r' < "$serial_log" | awk '
		/^\[ *[0-9][0-9]*\.[0-9][0-9]*\] boot_dump\.v1 guest\.topology / {
			count++
			for(i = 1; i <= NF; i++) {
				if($i ~ /^described_cpus=/) described = substr($i, 16)
				if($i ~ /^started_cpus=/) started = substr($i, 14)
			}
		}
		END {
			if(count != 1 || described !~ /^[0-9]+$/ || started !~ /^[0-9]+$/)
				exit 1
			print described, started
		}') || {
		printf 'QEMU integration requires exactly one valid guest topology record\n' >&2
		exit 1
	}
	set -- $topology
	if [ "$1" -ne "$qemu_smp" ] || [ "$2" -ne "$qemu_smp" ]; then
		printf 'QEMU integration topology mismatch: requested=%s described=%s started=%s\n' \
			"$qemu_smp" "$1" "$2" >&2
		exit 1
	fi
fi
if [ "$qemu_status" -ne 1 ]; then
	printf 'QEMU integration returned unexpected debug-exit status=%s (expected 1)\n' \
		"$qemu_status" >&2
	exit 1
fi
complete_line=$(tr -d '\r' < "$serial_log" | awk '
	{ sub(/^\[ *[0-9][0-9]*\.[0-9][0-9]*\] /, "") }
	/^test: complete / { count++; line = $0 }
	END {
		if(count != 1) exit 1
		print line
	}') || {
	printf 'QEMU integration requires exactly one test: complete line\n' >&2
	exit 1
}
set -- $complete_line
if [ "$#" -ne 11 ] || [ "$1" != test: ] || [ "$2" != complete ] \
		|| [ "${11}" != PASS ]; then
	printf 'QEMU integration has malformed or non-PASS complete line: %s\n' \
		"$complete_line" >&2
	exit 1
fi
iterations=${3#iterations=}
executed=${4#executed=}
skipped=${5#skipped=}
failures=${6#failures=}
pages=${7#pages=}
cooperative_tlb=${8#cooperative_tlb=}
seed=${9#seed=}
inject=${10#inject=}
case "$3 $4 $5 $6 $7 $8 $9 ${10}" in
	iterations=*' executed='*' skipped='*' failures='*' pages='*/*' cooperative_tlb='*' seed='*' inject='*) ;;
	*) printf 'QEMU integration complete fields are malformed: %s\n' "$complete_line" >&2; exit 1 ;;
esac
for value in "$iterations" "$executed" "$skipped" "$failures" \
		"$cooperative_tlb" "$seed"; do
	case $value in ''|*[!0-9]*) printf 'QEMU integration complete has non-numeric fields\n' >&2; exit 1 ;; esac
done
case $inject in ''|*[!0123456789abcdefABCDEF]*) printf 'QEMU integration complete has invalid inject mask\n' >&2; exit 1 ;; esac
final_pages=${pages%/*}
start_pages=${pages#*/}
case "$final_pages $start_pages" in
	*[!0-9\ ]*|' '*) printf 'QEMU integration complete has invalid pages\n' >&2; exit 1 ;;
esac
expected_total=$((expected_test_count * test_iterations))
expected_inject=$(printf '%x' "$test_inject")
if [ "$iterations" -ne "$test_iterations" ] \
		|| [ $((executed + skipped)) -ne "$expected_total" ] \
		|| [ "$failures" -ne 0 ] || [ "$final_pages" -ne "$start_pages" ] \
		|| [ "$seed" -ne "$test_seed" ] || [ "$inject" != "$expected_inject" ]; then
	printf 'QEMU integration complete metadata mismatch: expected iterations=%s total=%s failures=0 pages=N/N seed=%s inject=%s; got %s\n' \
		"$test_iterations" "$expected_total" "$test_seed" "$expected_inject" \
		"$complete_line" >&2
	exit 1
fi

if [ "${11}" = PASS ]; then
	pio_marker='test: phase5 COM2 IRQ3 mediated lifecycle verified'
	phase5_skip="  [SKIP] iter=0 test=phase5_synthetic min_cpus=2 online_cpus=1"
	if [ "${ZERO_QEMU_REQUIRE_PHASE5_MARKER:-0}" = 1 ] \
			&& grep -Fq "$phase5_skip" "$serial_log"; then
		if grep -Fq "$pio_marker" "$serial_log"; then
			printf 'QEMU integration emitted phase5 marker for a skipped test\n' >&2
			exit 1
		fi
	elif [ "${ZERO_QEMU_REQUIRE_PHASE5_MARKER:-0}" = 1 ] \
			&& ! grep -Fq "$pio_marker" "$serial_log"; then
		printf 'QEMU integration did not verify mediated COM2 IRQ3 lifecycle\n' >&2
		exit 1
	fi
	if [ "${ZERO_QEMU_REQUIRE_NO_SKIPS:-0}" = 1 ] && [ "$skipped" -ne 0 ]; then
		printf 'QEMU integration completed with skipped tests\n' >&2
		exit 1
	fi
	if [ "${ZERO_QEMU_REQUIRE_SKIPS:-0}" = 1 ] && [ "$skipped" -eq 0 ]; then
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
			| awk '
				{ sub(/^\[ *[0-9][0-9]*\.[0-9][0-9]*\] /, "") }
				/^  \[SKIP\] / { print }
			' | sort > "$actual_skips"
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
	printf 'QEMU integration profile %s: PASS tests_per_iteration=%s iterations=%s executed=%s skipped=%s\n' \
		"$test_profile" "$expected_test_count" "$iterations" "$executed" "$skipped"
	printf 'exit_reason=pass\n' >> "$run_dir/runner-terminal.txt"
	exit 0
fi
printf 'QEMU integration failed: host status=%s, log=%s\n' \
	"$qemu_status" "$serial_log (printed above)" >&2
exit 1
