from __future__ import annotations

import argparse
import contextlib
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import common
import image
import integration_manifest
import integration_oracle


def _sha(path: Path) -> str:
    return common.sha256_file(path)


def _boot_dump(profile: str, ovmf: Path, efi: Path, payload: Path,
               image_path: Path) -> None:
    qemu = common.command_identity(["qemu-system-x86_64", "--version"])
    print("boot dump runner:")
    print(f"boot_dump.v1 runner.begin kind=integration backend=qemu-{os.environ.get('ZERO_QEMU_ACCEL', 'tcg')}")
    print(
        "boot_dump.v1 runner.host "
        f"os={os.uname().sysname} kernel={os.uname().release} arch={os.uname().machine}"
    )
    print(
        "boot_dump.v1 runner.qemu "
        f"version={qemu} machine=q35 accelerator={os.environ.get('ZERO_QEMU_ACCEL', 'tcg')} "
        f"cpu={os.environ.get('ZERO_QEMU_CPU', 'max')} smp={os.environ.get('ZERO_QEMU_SMP', '4')} "
        "ram=implicit-qemu-default"
    )
    print(f"boot_dump.v1 runner.firmware kind=ovmf sha256={_sha(ovmf)}")
    print(
        "boot_dump.v1 runner.build "
        f"describe={os.environ.get('ZERO_BUILD_DESCRIBE', 'unknown')} "
        f"triple={os.environ.get('ZERO_BUILD_TRIPLE', 'unknown')} "
        f"toolchain={os.environ.get('ZERO_BUILD_TOOLCHAIN', 'unknown')} "
        f"mode={os.environ.get('ZERO_BUILD_MODE', 'unknown')} artifact_sha256={_sha(efi)}"
    )
    print(
        "boot_dump.v1 runner.test "
        f"profile={profile} seed={os.environ.get('ZERO_TEST_SEED', 'not-applicable')} "
        f"iterations={os.environ.get('ZERO_TEST_ITERATIONS', 'not-applicable')} "
        f"inject={os.environ.get('ZERO_TEST_INJECT', 'not-applicable')} "
        f"manifest_sha256={os.environ.get('ZERO_TEST_MANIFEST_SHA256', 'not-applicable')} "
        f"payload_sha256={os.environ.get('ZERO_TEST_PAYLOAD_SHA256', 'not-applicable')} "
        f"esp_image_sha256={os.environ.get('ZERO_TEST_ESP_IMAGE_SHA256', 'not-applicable')}"
    )
    print("boot_dump.v1 runner.end")


def _copy_failure(source: Path, destination: Path) -> None:
    parent = destination.parent
    parent.mkdir(parents=True, exist_ok=True)
    temporary = parent / f".{destination.name}.tmp.{os.getpid()}"
    shutil.rmtree(temporary, ignore_errors=True)
    if destination.exists():
        raise RuntimeError(f"evidence destination already exists: {destination}")
    shutil.copytree(source, temporary)
    (temporary / "preservation-complete").touch()
    temporary.replace(destination)


def run(arguments: argparse.Namespace) -> int:
    ovmf = Path(arguments.ovmf)
    source_esp = Path(arguments.esp)
    efi = Path(arguments.efi)
    expected = int(arguments.expected_test_count)
    smp = int(os.environ.get("ZERO_QEMU_SMP", "4"))
    accel = os.environ.get("ZERO_QEMU_ACCEL", "tcg")
    cpu = os.environ.get("ZERO_QEMU_CPU", "max")
    if accel not in ("tcg", "kvm"):
        print("ZERO_QEMU_ACCEL must be tcg or kvm", file=sys.stderr)
        return 1
    if accel == "kvm" and not os.access("/dev/kvm", os.R_OK | os.W_OK):
        print("ZERO_QEMU_ACCEL=kvm requires readable and writable /dev/kvm", file=sys.stderr)
        return 1

    source_manifest = source_esp / "efi/zero/test.mf"
    source_payload = source_esp / "efi/zero/ring3.bin"
    source_efi = source_esp / "efi/boot/bootx64.efi"
    if not all(path.is_file() for path in (source_manifest, source_payload, source_efi, ovmf)):
        print("QEMU integration manifest, payload, EFI, or OVMF artifact is missing", file=sys.stderr)
        return 1
    source_manifest_hash = _sha(source_manifest)
    source_payload_hash = _sha(source_payload)

    preserve = os.environ.get("ZERO_QEMU_PRESERVE_DIR")
    receipt_dir = Path(os.environ["ZERO_QEMU_RECEIPT_DIR"]) if os.environ.get("ZERO_QEMU_RECEIPT_DIR") else None
    run_dir = Path(tempfile.mkdtemp(prefix="zero-qemu."))
    force_preserve = False
    status = 1
    try:
        private_esp = run_dir / "esp"
        shutil.copytree(source_esp, private_esp)
        manifest_path = private_esp / "efi/zero/test.mf"
        payload_path = private_esp / "efi/zero/ring3.bin"
        esp_efi = private_esp / "efi/boot/bootx64.efi"
        manifest_hash = _sha(manifest_path)
        payload_hash = _sha(payload_path)
        if (manifest_hash != source_manifest_hash or payload_hash != source_payload_hash
                or _sha(source_manifest) != source_manifest_hash
                or _sha(source_payload) != source_payload_hash):
            raise RuntimeError("QEMU integration private ESP snapshot identity mismatch")

        values = integration_manifest.parse(manifest_path.read_bytes(), payload_path.read_bytes())
        iterations, seed, inject_mask, profile, payload_id, payload_size, payload_digest = values
        if payload_id != integration_manifest.PAYLOAD_ID or payload_digest != payload_hash \
                or payload_size != payload_path.stat().st_size:
            raise RuntimeError("QEMU integration runtime payload identity mismatch")
        os.environ.update({
            "ZERO_TEST_MANIFEST_SHA256": manifest_hash,
            "ZERO_TEST_PAYLOAD_SHA256": payload_hash,
            "ZERO_TEST_ITERATIONS": str(iterations),
            "ZERO_TEST_SEED": str(seed),
            "ZERO_TEST_INJECT": ",".join(
                name for name, bit in integration_manifest.INJECTION_BITS.items() if inject_mask & bit
            ),
            "ZERO_QEMU_TEST_PROFILE": profile,
        })

        image_result_path = os.environ.get("SCAFFOLD_IMAGE_RESULT")
        if image_result_path:
            image_result = image.verify_image_result(Path(image_result_path), private_esp / "efi")
            image_path = Path(str(image_result["artifact"]["path"]))
        else:
            image_path = run_dir / "esp.img"
            image_result_path = str(run_dir / "image-result.json")
            image_result = image.build_fat32_esp(
                private_esp / "efi", image_path, Path(image_result_path),
                [("efi", "EFI/boot/bootx64.efi"),
                 ("runtime-manifest", "EFI/zero/test.mf"),
                 ("runtime-payload", "EFI/zero/ring3.bin")],
            )
        os.environ["ZERO_TEST_ESP_IMAGE_SHA256"] = _sha(image_path)
        _boot_dump(profile, ovmf, efi, payload_path, image_path)

        qmp = run_dir / "qmp.sock"
        timeout_marker = run_dir / "host-timeout"
        serial = run_dir / "serial.log"
        qemu_log = run_dir / "qemu.log"
        qemu_argv = [
            "qemu-system-x86_64",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={ovmf}",
            "-drive", f"if=virtio,file={image_path},format=raw,readonly=on",
            "-machine", f"q35,accel={accel}", "-vga", "std", "-net", "none",
            "-smp", str(smp), "-display", "none", "-monitor", "none", "-no-reboot",
            "-cpu", cpu, "-chardev", f"file,id=serial0,path={serial}",
            "-serial", "chardev:serial0", "-chardev", "null,id=serial1",
            "-serial", "chardev:serial1", "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
            "-qmp", f"unix:{qmp},server=on,wait=off",
        ]
        qemu_timeout = int(os.environ.get("ZERO_QEMU_TIMEOUT", "120"))
        helper = [sys.executable, str(Path(__file__).with_name("qemu_process.py")),
                  "--timeout", str(qemu_timeout), "--qmp", str(qmp),
                  "--timeout-marker", str(timeout_marker), "--log", str(qemu_log), "--", *qemu_argv]
        result = common.run_command(helper, output_mode="live", execution_timeout=qemu_timeout + 15,
                                    termination_timeout=15)
        qemu_status = result.exit_code
        (run_dir / "runner-terminal.txt").write_text(f"qemu_status={qemu_status}\n", encoding="ascii")
        final_hashes = (_sha(manifest_path), _sha(payload_path), _sha(image_path),
                        _sha(source_manifest), _sha(source_payload))
        if final_hashes != (manifest_hash, payload_hash, os.environ["ZERO_TEST_ESP_IMAGE_SHA256"],
                            source_manifest_hash, source_payload_hash):
            raise RuntimeError("QEMU integration manifest or payload changed while the guest was running")
        receipt = {
            "schema": "scaffold.runner.v1",
            "kind": "integration",
            "run_spec_identity": os.environ.get("SCAFFOLD_RUN_SPEC_IDENTITY", "legacy-unbound"),
            "artifact_set_identity": os.environ.get("SCAFFOLD_ARTIFACT_SET_IDENTITY", "legacy-unbound"),
            "ovmf_path": str(ovmf), "ovmf_sha256": _sha(ovmf),
            "efi_path": str(efi), "efi_sha256": _sha(efi),
            "esp_efi_path": str(esp_efi), "esp_efi_sha256": _sha(esp_efi),
            "manifest_source_path": str(source_manifest),
            "manifest_source_sha256": source_manifest_hash,
            "manifest_path": str(manifest_path), "manifest_sha256": manifest_hash,
            "payload_id": payload_id, "payload_size": str(payload_size),
            "payload_source_path": str(source_payload),
            "payload_source_sha256": source_payload_hash,
            "payload_path": str(payload_path), "payload_sha256": payload_hash,
            "esp_image_path": str(image_path),
            "esp_image_sha256": os.environ["ZERO_TEST_ESP_IMAGE_SHA256"],
            "image_result_path": str(image_result_path),
            "image_spec_identity": str(image_result["spec_identity"]),
            "image_result_identity": str(image_result["identity"]),
            "qemu_version": common.command_identity(["qemu-system-x86_64", "--version"]),
            "qemu_accel": accel, "qemu_cpu": cpu, "qemu_smp": str(smp),
            "timeout_seconds": str(qemu_timeout), "profile": profile,
            "seed": str(seed), "iterations": str(iterations),
            "inject": os.environ.get("ZERO_TEST_INJECT", ""),
        }
        (run_dir / "runner-receipt.txt").write_text(
            "".join(f"{key}={value}\n" for key, value in receipt.items()), encoding="utf-8")
        status = integration_oracle.main([
            "--serial", str(serial), "--terminal", str(run_dir / "runner-terminal.txt"),
            "--timeout-marker", str(timeout_marker), "--qemu-status", str(qemu_status),
            "--expected-test-count", str(expected), "--qemu-smp", str(smp),
            "--timeout-seconds", str(qemu_timeout),
        ])
        return status
    except KeyboardInterrupt:
        force_preserve = True
        status = 130
        return status
    except (OSError, RuntimeError, ValueError, image.ImageError) as error:
        print(f"QEMU integration: {error}", file=sys.stderr)
        return 1
    finally:
        if receipt_dir is not None and (run_dir / "runner-terminal.txt").is_file():
            receipt_dir.mkdir(parents=True, exist_ok=True)
            for name in ("runner-receipt.txt", "runner-terminal.txt"):
                source = run_dir / name
                if source.is_file():
                    shutil.copyfile(source, receipt_dir / name)
            (receipt_dir / "receipt-complete").touch()
        if (status != 0 or force_preserve) and preserve:
            try:
                _copy_failure(run_dir, Path(preserve))
            except OSError as error:
                print(f"QEMU integration: could not preserve evidence: {error}", file=sys.stderr)
            shutil.rmtree(run_dir, ignore_errors=True)


def run_internal(*, ovmf: Path, source_esp: Path, efi: Path, expected_test_count: int,
                 environment: dict[str, str], log_path: Path, output_mode: str) -> common.CommandResult:
    started = time.monotonic()
    previous = os.environ.copy()
    try:
        os.environ.update(environment)
        with log_path.open("w", encoding="utf-8") as log, contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
            status = run(argparse.Namespace(
                ovmf=str(ovmf), esp=str(source_esp), expected_test_count=expected_test_count, efi=str(efi),
            ))
    finally:
        os.environ.clear()
        os.environ.update(previous)
    return common.CommandResult(["internal", "integration-qemu"], status, time.monotonic() - started, False)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("ovmf")
    parser.add_argument("esp")
    parser.add_argument("expected_test_count", type=int)
    parser.add_argument("efi")
    return run(parser.parse_args(argv))


if __name__ == "__main__":
    signal.signal(signal.SIGHUP, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    raise SystemExit(main())
