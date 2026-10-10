from __future__ import annotations

import hashlib
from pathlib import Path

import common


VALIDATION_PREREQUISITES = {
    "lto": ("$(CONFIG_STAMP)", "$(firstword $(C_OBJS))"),
    "efi-reproducible": (),
    "release-artifacts": ("$(ROOT_BUNDLE)",),
    "integration-artifacts": (
        "$(REGISTRY_BROKER_ELF)",
        "$(RING3_SMOKE_SUPERVISOR_ELF)",
        "$(RING3_SMOKE_SUPERVISOR_BIN)",
        "$(INTEGRATION_RUNTIME_PAYLOAD_BIN)",
    ),
}


def validate_ids(validation_ids: list[str]) -> None:
    unknown = [item for item in validation_ids if item not in VALIDATION_PREREQUISITES]
    if unknown:
        raise ValueError(f"unknown validation ID: {unknown[0]}")


def prerequisites(validation_ids: list[str]) -> list[str]:
    validate_ids(validation_ids)
    return list(dict.fromkeys(
        prerequisite
        for validation_id in validation_ids
        for prerequisite in VALIDATION_PREREQUISITES[validation_id]
    ))


def _run(argv: list[str], log_name: str, result_dir: Path,
         output_mode: str) -> common.CommandResult:
    return common.run_command(
        argv,
        log_path=result_dir / f"validation-{log_name}.log",
        execution_timeout=600,
        output_mode=output_mode,
    )


def _path(metadata: dict[str, str], key: str) -> Path:
    value = metadata.get(key)
    if not value:
        raise ValueError(f"build metadata is missing {key}")
    return common.REPO_ROOT / value


def _runtime_payload_isolation(metadata: dict[str, str], result_dir: Path,
                               output_mode: str) -> common.CommandResult:
    payload = _path(metadata, "runtime_payload")
    elf = _path(metadata, "symbols")
    efi = _path(metadata, "efi")
    original = payload.read_bytes()
    if not original:
        raise ValueError("runtime payload is empty")
    original_elf = hashlib.sha256(elf.read_bytes()).digest()
    original_efi = hashlib.sha256(efi.read_bytes()).digest()
    if original in elf.read_bytes() or original in efi.read_bytes():
        raise ValueError("runtime payload bytes are embedded in the kernel artifact")
    mutated = bytearray(original)
    mutated[0] ^= 0xff
    command = [
        "make", "all", "QEMU_INTEGRATION_TEST=1",
        f"BUILD_MODE={metadata['build_mode']}", f"CC={metadata['cc']}",
        f"CXX={metadata['cxx']}",
    ]
    result: common.CommandResult | None = None
    try:
        payload.write_bytes(mutated)
        result = _run(command, "runtime-payload-isolation", result_dir, output_mode)
        if result.exit_code == 0 and (
                hashlib.sha256(elf.read_bytes()).digest() != original_elf
                or hashlib.sha256(efi.read_bytes()).digest() != original_efi
                or bytes(mutated) in elf.read_bytes()
                or bytes(mutated) in efi.read_bytes()):
            result = common.CommandResult(
                result.argv, 1, result.duration_seconds, result.timed_out,
            )
    finally:
        payload.write_bytes(original)
        restore = _run(command, "runtime-payload-restore", result_dir, output_mode)
        if result is None:
            result = restore
        elif restore.exit_code != 0:
            result.exit_code = restore.exit_code
    return result


def run(validation_id: str, metadata: dict[str, str], *, result_dir: Path,
        output_mode: str) -> common.CommandResult:
    validate_ids([validation_id])
    elf = str(_path(metadata, "symbols"))
    efi = str(_path(metadata, "efi"))
    epoch = metadata["source_date_epoch"]
    if validation_id == "lto":
        argv = ["sh", "scripts/check-lto.sh", metadata["cc"],
                str(_path(metadata, "config_stamp")), str(_path(metadata, "lto_object"))]
    elif validation_id == "efi-reproducible":
        # check-efi-reproducible.sh 只消费 objcopy/elf/efi/epoch 四个参数；embedded root 删除后
        # 已无 external_root 分支，故不再传第 5 个（无消费者）实参。
        argv = ["sh", "scripts/check-efi-reproducible.sh", metadata["objcopy"], elf, efi, epoch]
    elif validation_id == "release-artifacts":
        for index, checker in enumerate((
                ["python3", "scripts/check-kernel-service-isolation.py", elf],
                ["python3", "scripts/check-release-artifacts.py", "production-external",
                 elf, efi, epoch, "0x1000000"],
                ), 1):
            result = _run(checker, f"{validation_id}-{index}", result_dir, output_mode)
            if result.exit_code != 0 or result.timed_out:
                return result
        return result
    else:
        for index, checker in enumerate((
                ["python3", "scripts/check-release-artifacts.py", "integration", elf, efi, epoch],
                ["python3", "scripts/check-kernel-service-isolation.py", elf,
                 "zero_experimental_registry_,zero_supervisor_,zero_spawn_,zero_native_",
                 str(_path(metadata, "registry_broker_elf"))],
                ["python3", "scripts/check-ring3-smoke-supervisor.py",
                 str(_path(metadata, "smoke_supervisor_elf")),
                 str(_path(metadata, "smoke_supervisor_bin")), elf, efi],
                ["python3", "scripts/check-active-device-integration-artifacts.py", elf, efi],
                ), 1):
            result = _run(checker, f"{validation_id}-{index}", result_dir, output_mode)
            if result.exit_code != 0 or result.timed_out:
                return result
        return _runtime_payload_isolation(metadata, result_dir, output_mode)
    return _run(argv, validation_id, result_dir, output_mode)
