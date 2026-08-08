#!/bin/sh

boot_dump_value() {
	printf '%s' "$1" | LC_ALL=C tr -c 'A-Za-z0-9._:+/@=-' '_'
}

boot_dump_emit() {
	runner=$1
	firmware_path=$2
	artifact_path=$3
	profile=$4
	qemu_version=$(qemu-system-x86_64 --version 2>/dev/null \
		| awk 'NR == 1 { print; exit }')
	firmware_hash=unknown
	artifact_hash=unknown
	if [ -f "$firmware_path" ]; then
		firmware_hash=$(sha256sum "$firmware_path" | awk '{print $1}')
	fi
	if [ -f "$artifact_path" ]; then
		artifact_hash=$(sha256sum "$artifact_path" | awk '{print $1}')
	fi

	printf 'boot dump runner:\n'
	printf 'boot_dump.v1 runner.begin kind=%s backend=qemu-%s\n' \
		"$(boot_dump_value "$runner")" \
		"$(boot_dump_value "${ZERO_QEMU_ACCEL:-tcg}")"
	printf 'boot_dump.v1 runner.host os=%s kernel=%s arch=%s\n' \
		"$(boot_dump_value "$(uname -s 2>/dev/null || printf unknown)")" \
		"$(boot_dump_value "$(uname -r 2>/dev/null || printf unknown)")" \
		"$(boot_dump_value "$(uname -m 2>/dev/null || printf unknown)")"
	printf 'boot_dump.v1 runner.qemu version=%s machine=q35 accelerator=%s cpu=%s smp=%s ram=implicit-qemu-default\n' \
		"$(boot_dump_value "${qemu_version:-unknown}")" \
		"$(boot_dump_value "${ZERO_QEMU_ACCEL:-tcg}")" \
		"$(boot_dump_value "${ZERO_QEMU_CPU:-max}")" \
		"$(boot_dump_value "${ZERO_QEMU_SMP:-4}")"
	printf 'boot_dump.v1 runner.firmware kind=ovmf sha256=%s\n' \
		"$firmware_hash"
	printf 'boot_dump.v1 runner.build describe=%s triple=%s toolchain=%s mode=%s artifact_sha256=%s\n' \
		"$(boot_dump_value "${ZERO_BUILD_DESCRIBE:-unknown}")" \
		"$(boot_dump_value "${ZERO_BUILD_TRIPLE:-unknown}")" \
		"$(boot_dump_value "${ZERO_BUILD_TOOLCHAIN:-unknown}")" \
		"$(boot_dump_value "${ZERO_BUILD_MODE:-unknown}")" \
		"$artifact_hash"
	printf 'boot_dump.v1 runner.test profile=%s seed=%s iterations=%s inject=%s manifest_sha256=%s payload_sha256=%s esp_image_sha256=%s\n' \
		"$(boot_dump_value "$profile")" \
		"$(boot_dump_value "${ZERO_TEST_SEED:-not-applicable}")" \
		"$(boot_dump_value "${ZERO_TEST_ITERATIONS:-not-applicable}")" \
		"$(boot_dump_value "${ZERO_TEST_INJECT_MASK:-not-applicable}")" \
		"$(boot_dump_value "${ZERO_TEST_MANIFEST_SHA256:-not-applicable}")" \
		"$(boot_dump_value "${ZERO_TEST_PAYLOAD_SHA256:-not-applicable}")" \
		"$(boot_dump_value "${ZERO_TEST_ESP_IMAGE_SHA256:-not-applicable}")"
	printf 'boot_dump.v1 runner.end\n'
}
