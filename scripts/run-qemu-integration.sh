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
if [ -n "${SCAFFOLD_IMAGE_RESULT:-}" ]; then
	image_result_path=$SCAFFOLD_IMAGE_RESULT
	image_values=$(python3 tools/scaffold/image.py verify \
		--result "$image_result_path" --source-efi "$esp_dir/efi") || exit 1
else
	image_result_path="$run_dir/image-result.json"
	image_values=$(python3 tools/scaffold/image.py build \
		--source-efi "$esp_dir/efi" \
		--output "$esp_image" \
		--result "$image_result_path" \
		--member efi=EFI/boot/bootx64.efi \
		--member runtime-manifest=EFI/zero/test.mf \
		--member runtime-payload=EFI/zero/ring3.bin) || exit 1
fi
set -- $image_values
if [ "$#" -ne 3 ] && [ "$#" -ne 4 ]; then
	printf 'QEMU integration image builder returned malformed identity data\n' >&2
	exit 1
fi
esp_image_hash=$1
image_spec_identity=$2
image_result_identity=$3
if [ "$#" -eq 4 ]; then esp_image=$4; fi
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
force_preserve=0
interrupted() {
	force_preserve=1
	exit 130
}
cleanup() {
	cleanup_status=$?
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
	printf 'run_spec_identity=%s\n' "${SCAFFOLD_RUN_SPEC_IDENTITY:-legacy-unbound}"
	printf 'artifact_set_identity=%s\n' "${SCAFFOLD_ARTIFACT_SET_IDENTITY:-legacy-unbound}"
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
	printf 'image_result_path=%s\nimage_spec_identity=%s\nimage_result_identity=%s\n' \
		"$image_result_path" "$image_spec_identity" "$image_result_identity"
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
python3 tools/scaffold/qemu_process.py \
	--timeout "$qemu_timeout" \
	--qmp "$qmp_socket" \
	--timeout-marker "$timeout_marker" \
	--log "$run_dir/qemu.log" -- \
	qemu-system-x86_64 \
	-drive "if=pflash,format=raw,unit=0,readonly=on,file=$ovmf_path" \
	-drive "if=virtio,file=$esp_image,format=raw,readonly=on" \
	-machine "q35,accel=$qemu_accel" -vga std -net none -smp "$qemu_smp" -display none -monitor none -no-reboot \
	-cpu "$qemu_cpu" \
	-chardev "file,id=serial0,path=$serial_log" -serial chardev:serial0 \
	-chardev "null,id=serial1" -serial chardev:serial1 \
	-device isa-debug-exit,iobase=0xf4,iosize=0x04 \
	-qmp "unix:$qmp_socket,server=on,wait=off"
qemu_status=$?
printf 'qemu_status=%s\n' "$qemu_status" >> "$run_dir/runner-terminal.txt"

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
python3 tools/scaffold/integration_oracle.py \
	--serial "$serial_log" \
	--terminal "$run_dir/runner-terminal.txt" \
	--timeout-marker "$timeout_marker" \
	--qemu-status "$qemu_status" \
	--expected-test-count "$expected_test_count" \
	--qemu-smp "$qemu_smp" \
	--timeout-seconds "$qemu_timeout"
exit $?
