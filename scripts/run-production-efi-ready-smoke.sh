#!/bin/sh
set -eu

ovmf_path=${1:?OVMF path is required}
efi_path=${2:?production EFI path is required}
expected_hash=${3:?exact production EFI SHA-256 is required}
profile=${4:?production init profile is required}
case "$profile" in
	generic) expected_device_markers=0 ;;
	q35-acceptance) expected_device_markers=1 ;;
	*) printf 'invalid production init profile: %s\n' "$profile" >&2; exit 1 ;;
esac
marker='zero: production init ready'
lifecycle_marker='zero: production lifecycle verified'
device_catalog_marker='zero: production experimental device catalog opened'
com2_marker='zero: production experimental COM2 claim verified'
com2_ready_marker='zero: production experimental COM2 driver READY verified'
com2_service_marker='zero: production experimental COM2 serial service verified'
com2_payload_u2='uart-u2-pass'
com2_payload_u3='uart-u3-pass'
vga_marker='zero: production experimental VGA claim verified'
denied_marker='zero: unauthorized child debug marker'

count_marker() {
	tr -d '\r' < "$serial_log" | awk -v marker="$1" '
		{ sub(/^\[ *[0-9][0-9]*\.[0-9][0-9]*\] /, "") }
		$0 == marker { count++ }
		END { print count + 0 }
	'
}

count_com2_payload() {
	[ -f "$com2_log" ] || { printf '0\n'; return; }
	tr -d '\r' < "$com2_log" | awk -v payload="$1" '
		$0 == payload { count++ }
		END { print count + 0 }
	'
}

if ! command -v socat >/dev/null 2>&1; then
	printf 'production EFI ready smoke requires socat for QMP shutdown\n' >&2
	exit 1
fi

actual_hash=$(sha256sum "$efi_path" | awk '{print $1}')
if [ "$actual_hash" != "$expected_hash" ]; then
	printf 'production EFI hash mismatch: expected=%s artifact=%s\n' \
		"$expected_hash" "$actual_hash" >&2
	exit 1
fi

run_dir=$(mktemp -d /tmp/zero-production-ready.XXXXXX)
esp_dir="$run_dir/esp"
esp_boot_dir="$esp_dir/efi/boot"
mkdir -p "$esp_boot_dir"
esp_efi="$esp_boot_dir/bootx64.efi"
cp "$efi_path" "$esp_efi"
esp_hash=$(sha256sum "$esp_efi" | awk '{print $1}')
if [ "$esp_hash" != "$expected_hash" ]; then
	printf 'production EFI private ESP hash mismatch: expected=%s esp=%s\n' \
		"$expected_hash" "$esp_hash" >&2
	exit 1
fi
serial_log="$run_dir/serial.log"
com2_log="$run_dir/com2.log"
qmp_socket="$run_dir/qmp.sock"
qemu_pid=
cleanup() {
	if [ -n "$qemu_pid" ] && kill -0 "$qemu_pid" 2>/dev/null; then
		kill "$qemu_pid" 2>/dev/null || true
		wait "$qemu_pid" 2>/dev/null || true
	fi
	rm -rf -- "$run_dir"
}
trap cleanup EXIT HUP INT TERM

qemu_smp=${ZERO_QEMU_SMP:-4}
qemu_cpu=${ZERO_QEMU_CPU:-max}
qemu_accel=${ZERO_QEMU_ACCEL:-tcg}
qemu_timeout=${ZERO_QEMU_TIMEOUT:-60}

printf 'production EFI ready smoke: hash=%s accel=%s cpu=%s smp=%s timeout=%ss\n' \
	"$expected_hash" "$qemu_accel" "$qemu_cpu" "$qemu_smp" "$qemu_timeout"
qemu-system-x86_64 \
	-drive "if=pflash,format=raw,unit=0,readonly=on,file=$ovmf_path" \
	-drive "file=fat:rw:$esp_dir,format=raw" \
	-machine "q35,accel=$qemu_accel" -vga std -net none -smp "$qemu_smp" \
	-display none -monitor none -no-reboot -cpu "$qemu_cpu" \
	-chardev "file,id=serial0,path=$serial_log" -serial chardev:serial0 \
	-chardev "file,id=serial1,path=$com2_log" -serial chardev:serial1 \
	-qmp "unix:$qmp_socket,server=on,wait=off" &
qemu_pid=$!

elapsed=0
while [ "$elapsed" -lt "$qemu_timeout" ]; do
	if [ -f "$serial_log" ] && [ "$(count_marker "$marker")" -eq 1 ]; then
		break
	fi
	if ! kill -0 "$qemu_pid" 2>/dev/null; then
		wait "$qemu_pid" || true
		printf 'production EFI exited before exact ready marker\n' >&2
		exit 1
	fi
	sleep 1
	elapsed=$((elapsed + 1))
done

marker_count=$(count_marker "$marker")
lifecycle_marker_count=$(count_marker "$lifecycle_marker")
device_catalog_marker_count=$(count_marker "$device_catalog_marker")
com2_marker_count=$(count_marker "$com2_marker")
com2_ready_marker_count=$(count_marker "$com2_ready_marker")
com2_service_marker_count=$(count_marker "$com2_service_marker")
com2_payload_u2_count=$(count_com2_payload "$com2_payload_u2")
com2_payload_u3_count=$(count_com2_payload "$com2_payload_u3")
vga_marker_count=$(count_marker "$vga_marker")
denied_marker_count=$(count_marker "$denied_marker")
if [ "$marker_count" -ne 1 ] || [ "$lifecycle_marker_count" -ne 1 ] \
		|| [ "$device_catalog_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_ready_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_service_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_payload_u2_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_payload_u3_count" -ne "$((expected_device_markers * 2))" ] \
		|| [ "$vga_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$denied_marker_count" -ne 0 ]; then
	printf 'production EFI marker mismatch: ready=%s lifecycle=%s device-catalog=%s experimental-com2=%s experimental-com2-ready=%s experimental-com2-service=%s com2-u2=%s com2-u3=%s experimental-vga=%s denied-child=%s\n' \
		"$marker_count" "$lifecycle_marker_count" \
		"$device_catalog_marker_count" \
		"$com2_marker_count" \
		"$com2_ready_marker_count" \
		"$com2_service_marker_count" \
		"$com2_payload_u2_count" \
		"$com2_payload_u3_count" \
		"$vga_marker_count" \
		"$denied_marker_count" >&2
	exit 1
fi

{
	printf '%s\n' '{"execute":"qmp_capabilities"}'
	printf '%s\n' '{"execute":"quit"}'
} | socat -T 3 - "UNIX-CONNECT:$qmp_socket" >/dev/null 2>&1 || true

wait "$qemu_pid"
qemu_status=$?
qemu_pid=
if [ "$qemu_status" -ne 0 ]; then
	printf 'production EFI QMP quit returned status=%s\n' "$qemu_status" >&2
	exit 1
fi
marker_count=$(count_marker "$marker")
lifecycle_marker_count=$(count_marker "$lifecycle_marker")
device_catalog_marker_count=$(count_marker "$device_catalog_marker")
com2_marker_count=$(count_marker "$com2_marker")
com2_ready_marker_count=$(count_marker "$com2_ready_marker")
com2_service_marker_count=$(count_marker "$com2_service_marker")
com2_payload_u2_count=$(count_com2_payload "$com2_payload_u2")
com2_payload_u3_count=$(count_com2_payload "$com2_payload_u3")
vga_marker_count=$(count_marker "$vga_marker")
denied_marker_count=$(count_marker "$denied_marker")
if [ "$marker_count" -ne 1 ] || [ "$lifecycle_marker_count" -ne 1 ] \
		|| [ "$device_catalog_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_ready_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_service_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_payload_u2_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_payload_u3_count" -ne "$((expected_device_markers * 2))" ] \
		|| [ "$vga_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$denied_marker_count" -ne 0 ]; then
	printf 'production EFI marker count changed: ready=%s lifecycle=%s device-catalog=%s experimental-com2=%s experimental-com2-ready=%s experimental-com2-service=%s com2-u2=%s com2-u3=%s experimental-vga=%s denied-child=%s\n' \
		"$marker_count" "$lifecycle_marker_count" \
		"$device_catalog_marker_count" \
		"$com2_marker_count" \
		"$com2_ready_marker_count" \
		"$com2_service_marker_count" \
		"$com2_payload_u2_count" \
		"$com2_payload_u3_count" \
		"$vga_marker_count" \
		"$denied_marker_count" >&2
	exit 1
fi
printf 'production EFI ready smoke: profile=%s exact markers, hash and QMP quit PASS\n' "$profile"
