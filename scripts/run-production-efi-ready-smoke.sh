#!/bin/sh
set -eu

. ./scripts/machine-evidence.sh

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
com2_payload_u4='uart-u4'
vga_marker='zero: production experimental VGA claim verified'
denied_marker='zero: unauthorized child debug marker'
adapter_pre_marker='zero: production adapter injected COM2 pre-start failure'
adapter_post_marker='zero: production adapter injected COM2 post-start failure'
adapter_reconcile_marker='zero: production adapter COM2 reconcile complete'
adapter_cleanup_marker='zero: production adapter COM2 direct cleanup complete'
adapter_restart_marker='zero: production adapter COM2 recovery incarnation started'
adapter_claim_marker='zero: production adapter COM2 recovery claim prepared'
adapter_spawn_marker='zero: production adapter COM2 recovery spawn complete'
adapter_enroll_marker='zero: production adapter COM2 recovery enrollment complete'
adapter_vga_failure_marker='zero: production adapter injected VGA post-start failure'
adapter_vga_cleanup_marker='zero: production adapter VGA cleanup complete'
adapter_regression=${ZERO_PRODUCTION_ADAPTER_REGRESSION:-0}
dmar_topology=${ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY:-0}
expected_vga_markers=$expected_device_markers
if [ "$adapter_regression" = 1 ]; then expected_vga_markers=0; fi

count_marker() {
	tr -d '\r' < "$serial_log" | awk -v marker="$1" '
		{ sub(/^\[ *[0-9][0-9]*\.[0-9][0-9]*\] /, "") }
		$0 == marker { count++ }
		END { print count + 0 }
	'
}

com2_exact() {
	[ -f "$com2_log" ] || { [ "$profile" = generic ]; return; }
	if [ "$profile" = generic ]; then
		! LC_ALL=C grep -a -q 'uart-' "$com2_log"
		return
	fi
	actual_size=$(wc -c < "$com2_log")
	expected_size=$(wc -c < "$expected_com2_log")
	[ "$actual_size" -ge "$expected_size" ] || return 1
	prefix_size=$((actual_size - expected_size))
	dd if="$com2_log" of="$run_dir/com2-prefix.log" bs=1 count="$prefix_size" \
		status=none
	dd if="$com2_log" of="$run_dir/com2-service.log" bs=1 skip="$prefix_size" \
		status=none
	! LC_ALL=C grep -a -q 'uart-' "$run_dir/com2-prefix.log" \
		&& cmp -s "$run_dir/com2-service.log" "$expected_com2_log"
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
expected_com2_log="$run_dir/expected-com2.log"
if [ "$profile" = q35-acceptance ]; then
	printf '%s\n%s\n%s\n' "$com2_payload_u2" "$com2_payload_u3" \
		"$com2_payload_u4" > "$expected_com2_log"
else
	: > "$expected_com2_log"
fi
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
qemu_iommu_args=
if [ "$dmar_topology" = 1 ]; then
	qemu_iommu_args='-device intel-iommu,aw-bits=39,intremap=off,caching-mode=off,device-iotlb=off'
fi

printf 'production EFI ready smoke: hash=%s accel=%s cpu=%s smp=%s timeout=%ss\n' \
	"$expected_hash" "$qemu_accel" "$qemu_cpu" "$qemu_smp" "$qemu_timeout"
machine_evidence_emit production "$ovmf_path" "$efi_path" "$profile"
qemu-system-x86_64 \
	-drive "if=pflash,format=raw,unit=0,readonly=on,file=$ovmf_path" \
	-drive "file=fat:rw:$esp_dir,format=raw" \
	-machine "q35,accel=$qemu_accel" -vga std -net none -smp "$qemu_smp" \
	-display none -monitor none -no-reboot -cpu "$qemu_cpu" \
	-chardev "file,id=serial0,path=$serial_log" -serial chardev:serial0 \
	-chardev "file,id=serial1,path=$com2_log" -serial chardev:serial1 \
	-qmp "unix:$qmp_socket,server=on,wait=off" $qemu_iommu_args &
qemu_pid=$!

elapsed=0
stable_samples=0
while [ "$elapsed" -lt "$qemu_timeout" ]; do
	if [ -f "$serial_log" ] && [ "$(count_marker "$marker")" -eq 1 ] \
			&& com2_exact; then
		stable_samples=$((stable_samples + 1))
		if [ "$stable_samples" -eq 2 ]; then break; fi
	else
		stable_samples=0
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
vga_marker_count=$(count_marker "$vga_marker")
denied_marker_count=$(count_marker "$denied_marker")
adapter_pre_marker_count=$(count_marker "$adapter_pre_marker")
adapter_post_marker_count=$(count_marker "$adapter_post_marker")
adapter_reconcile_marker_count=$(count_marker "$adapter_reconcile_marker")
adapter_cleanup_marker_count=$(count_marker "$adapter_cleanup_marker")
adapter_restart_marker_count=$(count_marker "$adapter_restart_marker")
adapter_claim_marker_count=$(count_marker "$adapter_claim_marker")
adapter_spawn_marker_count=$(count_marker "$adapter_spawn_marker")
adapter_enroll_marker_count=$(count_marker "$adapter_enroll_marker")
adapter_vga_failure_marker_count=$(count_marker "$adapter_vga_failure_marker")
adapter_vga_cleanup_marker_count=$(count_marker "$adapter_vga_cleanup_marker")
guest_evidence_begin=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.begin ' "$serial_log" || true)
guest_evidence_end=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.end' "$serial_log" || true)
dmar_parsed_count=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.dmar parsed=1 haw=39 ' "$serial_log" || true)
dmar_capability_count=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.iommu implementation=capability-only units=1 translation=disabled ' \
	"$serial_log" || true)
vtd_unit_count=$(LC_ALL=C grep -a -E -c \
	'machine_evidence\.v1 guest\.vtd_unit index=0 segment=0000 register_base=[0-9a-f]{16} ver=[0-9a-f]{8} cap=[0-9a-f]{16} ecap=[0-9a-f]{16} translation_enabled=0' \
	"$serial_log" || true)
vtd_plan_count=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.vtd_plan state=ready mode=legacy units=1 ' \
	"$serial_log" || true)
cache_writeback_count=$(LC_ALL=C grep -a -E -c \
	'machine_evidence\.v1 guest\.cache line_bytes=[1-9][0-9]* writeback=(clwb|clflushopt|clflush)' \
	"$serial_log" || true)
if [ "$marker_count" -ne 1 ] || [ "$lifecycle_marker_count" -ne 1 ] \
		|| [ "$device_catalog_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_ready_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_service_marker_count" -ne "$expected_device_markers" ] \
		|| ! com2_exact \
		|| [ "$vga_marker_count" -ne "$expected_vga_markers" ] \
		|| [ "$denied_marker_count" -ne 0 ] \
		|| { [ "$adapter_regression" = 1 ] \
			&& { [ "$adapter_pre_marker_count" -ne 1 ] \
				|| [ "$adapter_post_marker_count" -ne 1 ] \
				|| [ "$adapter_reconcile_marker_count" -ne 3 ] \
				|| [ "$adapter_cleanup_marker_count" -ne 1 ] \
				|| [ "$adapter_restart_marker_count" -ne 3 ] \
				|| [ "$adapter_claim_marker_count" -ne 3 ] \
				|| [ "$adapter_spawn_marker_count" -ne 3 ] \
				|| [ "$adapter_enroll_marker_count" -ne 3 ] \
				|| [ "$adapter_vga_failure_marker_count" -ne 1 ] \
				|| [ "$adapter_vga_cleanup_marker_count" -ne 1 ]; }; } \
		|| { [ "$adapter_regression" != 1 ] \
			&& { [ "$adapter_pre_marker_count" -ne 0 ] \
				|| [ "$adapter_post_marker_count" -ne 0 ] \
				|| [ "$adapter_reconcile_marker_count" -ne 0 ] \
				|| [ "$adapter_cleanup_marker_count" -ne 0 ] \
				|| [ "$adapter_restart_marker_count" -ne 0 ] \
				|| [ "$adapter_claim_marker_count" -ne 0 ] \
				|| [ "$adapter_spawn_marker_count" -ne 0 ] \
				|| [ "$adapter_enroll_marker_count" -ne 0 ] \
				|| [ "$adapter_vga_failure_marker_count" -ne 0 ] \
				|| [ "$adapter_vga_cleanup_marker_count" -ne 0 ]; }; } \
		|| [ "$guest_evidence_begin" -ne 1 ] \
		|| [ "$guest_evidence_end" -ne 1 ] \
		|| { [ "$dmar_topology" = 1 ] \
			&& { [ "$dmar_parsed_count" -ne 1 ] \
				|| [ "$dmar_capability_count" -ne 1 ] \
				|| [ "$vtd_unit_count" -ne 1 ] \
				|| [ "$vtd_plan_count" -ne 1 ] \
				|| [ "$cache_writeback_count" -ne 1 ]; }; } \
		|| { [ "$dmar_topology" != 1 ] \
			&& { [ "$dmar_parsed_count" -ne 0 ] \
				|| [ "$dmar_capability_count" -ne 0 ] \
				|| [ "$vtd_unit_count" -ne 0 ] \
				|| [ "$vtd_plan_count" -ne 0 ]; }; }; then
	printf 'production EFI marker mismatch: ready=%s lifecycle=%s device-catalog=%s experimental-com2=%s experimental-com2-ready=%s experimental-com2-service=%s com2-exact=%s experimental-vga=%s denied-child=%s adapter-pre=%s adapter-post=%s\n' \
		"$marker_count" "$lifecycle_marker_count" \
		"$device_catalog_marker_count" \
		"$com2_marker_count" \
		"$com2_ready_marker_count" \
		"$com2_service_marker_count" \
		"$(com2_exact && printf yes || printf no)" \
		"$vga_marker_count" \
		"$denied_marker_count" "$adapter_pre_marker_count" \
		"$adapter_post_marker_count" >&2
	printf 'production EFI machine evidence mismatch: begin=%s end=%s\n' \
		"$guest_evidence_begin" "$guest_evidence_end" >&2
	if [ "$dmar_topology" = 1 ]; then
		printf 'production EFI VT-d evidence:\n' >&2
		LC_ALL=C grep -a 'machine_evidence.v1 guest.\(cache\|dmar\|vtd_\|iommu\)' \
			"$serial_log" >&2 || true
	fi
	if [ "$adapter_regression" = 1 ]; then
		printf 'production adapter recovery markers:\n' >&2
		LC_ALL=C grep -a 'zero: production adapter' "$serial_log" >&2 || true
	fi
	if ! com2_exact; then
		printf 'production EFI COM2 expected bytes:\n' >&2
		od -An -tx1 -v "$expected_com2_log" >&2
		printf 'production EFI COM2 actual bytes:\n' >&2
		if [ -f "$com2_log" ]; then od -An -tx1 -v "$com2_log" >&2; fi
	fi
	exit 1
fi

qmp_response="$run_dir/qmp-response.log"
{
	printf '%s\n' '{"execute":"qmp_capabilities"}'
	printf '%s\n' '{"execute":"quit"}'
} | socat -T 3 - "UNIX-CONNECT:$qmp_socket" > "$qmp_response" 2>&1 || true
if ! LC_ALL=C grep -a -q '"return"' "$qmp_response"; then
	printf 'production EFI QMP quit failed\n' >&2
	exit 1
fi

exit_elapsed=0
while kill -0 "$qemu_pid" 2>/dev/null && [ "$exit_elapsed" -lt 10 ]; do
	sleep 1
	exit_elapsed=$((exit_elapsed + 1))
done
if kill -0 "$qemu_pid" 2>/dev/null; then
	printf 'production EFI QMP quit timed out\n' >&2
	exit 1
fi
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
vga_marker_count=$(count_marker "$vga_marker")
denied_marker_count=$(count_marker "$denied_marker")
adapter_pre_marker_count=$(count_marker "$adapter_pre_marker")
adapter_post_marker_count=$(count_marker "$adapter_post_marker")
adapter_reconcile_marker_count=$(count_marker "$adapter_reconcile_marker")
adapter_cleanup_marker_count=$(count_marker "$adapter_cleanup_marker")
adapter_restart_marker_count=$(count_marker "$adapter_restart_marker")
adapter_claim_marker_count=$(count_marker "$adapter_claim_marker")
adapter_spawn_marker_count=$(count_marker "$adapter_spawn_marker")
adapter_enroll_marker_count=$(count_marker "$adapter_enroll_marker")
adapter_vga_failure_marker_count=$(count_marker "$adapter_vga_failure_marker")
adapter_vga_cleanup_marker_count=$(count_marker "$adapter_vga_cleanup_marker")
guest_evidence_begin=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.begin ' "$serial_log" || true)
guest_evidence_end=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.end' "$serial_log" || true)
dmar_parsed_count=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.dmar parsed=1 haw=39 ' "$serial_log" || true)
dmar_capability_count=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.iommu implementation=capability-only units=1 translation=disabled ' \
	"$serial_log" || true)
vtd_unit_count=$(LC_ALL=C grep -a -E -c \
	'machine_evidence\.v1 guest\.vtd_unit index=0 segment=0000 register_base=[0-9a-f]{16} ver=[0-9a-f]{8} cap=[0-9a-f]{16} ecap=[0-9a-f]{16} translation_enabled=0' \
	"$serial_log" || true)
vtd_plan_count=$(LC_ALL=C grep -a -c \
	'machine_evidence.v1 guest.vtd_plan state=ready mode=legacy units=1 ' \
	"$serial_log" || true)
cache_writeback_count=$(LC_ALL=C grep -a -E -c \
	'machine_evidence\.v1 guest\.cache line_bytes=[1-9][0-9]* writeback=(clwb|clflushopt|clflush)' \
	"$serial_log" || true)
if [ "$marker_count" -ne 1 ] || [ "$lifecycle_marker_count" -ne 1 ] \
		|| [ "$device_catalog_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_ready_marker_count" -ne "$expected_device_markers" ] \
		|| [ "$com2_service_marker_count" -ne "$expected_device_markers" ] \
		|| ! com2_exact \
		|| [ "$vga_marker_count" -ne "$expected_vga_markers" ] \
		|| [ "$denied_marker_count" -ne 0 ] \
		|| { [ "$adapter_regression" = 1 ] \
			&& { [ "$adapter_pre_marker_count" -ne 1 ] \
				|| [ "$adapter_post_marker_count" -ne 1 ] \
				|| [ "$adapter_reconcile_marker_count" -ne 3 ] \
				|| [ "$adapter_cleanup_marker_count" -ne 1 ] \
				|| [ "$adapter_restart_marker_count" -ne 3 ] \
				|| [ "$adapter_claim_marker_count" -ne 3 ] \
				|| [ "$adapter_spawn_marker_count" -ne 3 ] \
				|| [ "$adapter_enroll_marker_count" -ne 3 ] \
				|| [ "$adapter_vga_failure_marker_count" -ne 1 ] \
				|| [ "$adapter_vga_cleanup_marker_count" -ne 1 ]; }; } \
		|| { [ "$adapter_regression" != 1 ] \
			&& { [ "$adapter_pre_marker_count" -ne 0 ] \
				|| [ "$adapter_post_marker_count" -ne 0 ] \
				|| [ "$adapter_reconcile_marker_count" -ne 0 ] \
				|| [ "$adapter_cleanup_marker_count" -ne 0 ] \
				|| [ "$adapter_restart_marker_count" -ne 0 ] \
				|| [ "$adapter_claim_marker_count" -ne 0 ] \
				|| [ "$adapter_spawn_marker_count" -ne 0 ] \
				|| [ "$adapter_enroll_marker_count" -ne 0 ] \
				|| [ "$adapter_vga_failure_marker_count" -ne 0 ] \
				|| [ "$adapter_vga_cleanup_marker_count" -ne 0 ]; }; } \
		|| [ "$guest_evidence_begin" -ne 1 ] \
		|| [ "$guest_evidence_end" -ne 1 ] \
		|| { [ "$dmar_topology" = 1 ] \
			&& { [ "$dmar_parsed_count" -ne 1 ] \
				|| [ "$dmar_capability_count" -ne 1 ] \
				|| [ "$vtd_unit_count" -ne 1 ] \
				|| [ "$vtd_plan_count" -ne 1 ] \
				|| [ "$cache_writeback_count" -ne 1 ]; }; } \
		|| { [ "$dmar_topology" != 1 ] \
			&& { [ "$dmar_parsed_count" -ne 0 ] \
				|| [ "$dmar_capability_count" -ne 0 ] \
				|| [ "$vtd_unit_count" -ne 0 ] \
				|| [ "$vtd_plan_count" -ne 0 ]; }; }; then
	printf 'production EFI marker count changed: ready=%s lifecycle=%s device-catalog=%s experimental-com2=%s experimental-com2-ready=%s experimental-com2-service=%s com2-exact=%s experimental-vga=%s denied-child=%s\n' \
		"$marker_count" "$lifecycle_marker_count" \
		"$device_catalog_marker_count" \
		"$com2_marker_count" \
		"$com2_ready_marker_count" \
		"$com2_service_marker_count" \
		"$(com2_exact && printf yes || printf no)" \
		"$vga_marker_count" \
		"$denied_marker_count" >&2
	printf 'production EFI machine evidence count changed: begin=%s end=%s\n' \
		"$guest_evidence_begin" "$guest_evidence_end" >&2
	if [ "$dmar_topology" = 1 ]; then
		printf 'production EFI VT-d evidence:\n' >&2
		LC_ALL=C grep -a 'machine_evidence.v1 guest.\(cache\|dmar\|vtd_\|iommu\)' \
			"$serial_log" >&2 || true
	fi
	exit 1
fi
printf 'production EFI ready smoke: profile=%s exact markers, hash and QMP quit PASS\n' "$profile"
