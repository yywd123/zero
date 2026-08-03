#!/bin/sh

machine_evidence_value() {
	printf '%s' "$1" | LC_ALL=C tr -c 'A-Za-z0-9._:+/@=-' '_'
}

machine_evidence_emit() {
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

	printf 'machine_evidence.v1 runner.begin kind=%s backend=qemu-%s\n' \
		"$(machine_evidence_value "$runner")" \
		"$(machine_evidence_value "${ZERO_QEMU_ACCEL:-tcg}")"
	printf 'machine_evidence.v1 runner.host os=%s kernel=%s arch=%s\n' \
		"$(machine_evidence_value "$(uname -s 2>/dev/null || printf unknown)")" \
		"$(machine_evidence_value "$(uname -r 2>/dev/null || printf unknown)")" \
		"$(machine_evidence_value "$(uname -m 2>/dev/null || printf unknown)")"
	printf 'machine_evidence.v1 runner.qemu version=%s machine=q35 accelerator=%s cpu=%s smp=%s ram=implicit-qemu-default\n' \
		"$(machine_evidence_value "${qemu_version:-unknown}")" \
		"$(machine_evidence_value "${ZERO_QEMU_ACCEL:-tcg}")" \
		"$(machine_evidence_value "${ZERO_QEMU_CPU:-max}")" \
		"$(machine_evidence_value "${ZERO_QEMU_SMP:-4}")"
	printf 'machine_evidence.v1 runner.firmware kind=ovmf sha256=%s\n' \
		"$firmware_hash"
	printf 'machine_evidence.v1 runner.build describe=%s triple=%s toolchain=%s mode=%s artifact_sha256=%s\n' \
		"$(machine_evidence_value "${ZERO_BUILD_DESCRIBE:-unknown}")" \
		"$(machine_evidence_value "${ZERO_BUILD_TRIPLE:-unknown}")" \
		"$(machine_evidence_value "${ZERO_BUILD_TOOLCHAIN:-unknown}")" \
		"$(machine_evidence_value "${ZERO_BUILD_MODE:-unknown}")" \
		"$artifact_hash"
	printf 'machine_evidence.v1 runner.test profile=%s seed=%s iterations=%s inject=%s\n' \
		"$(machine_evidence_value "$profile")" \
		"$(machine_evidence_value "${ZERO_TEST_SEED:-not-applicable}")" \
		"$(machine_evidence_value "${ZERO_TEST_ITERATIONS:-not-applicable}")" \
		"$(machine_evidence_value "${ZERO_TEST_INJECT_MASK:-not-applicable}")"
	printf 'machine_evidence.v1 runner.end\n'
}
