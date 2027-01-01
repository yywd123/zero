from __future__ import annotations

import argparse
import contextlib
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import TYPE_CHECKING

import common
from attempt_journal import ATTEMPT_JOURNAL_SCHEMA, AttemptJournal, stream_identity
import image
import integration_manifest
import integration_oracle
from qmp import QMP_JOURNAL_SCHEMA
from structured_kv import format_value

if TYPE_CHECKING:
    import prepared_input


def _sha(path: Path) -> str:
    return common.sha256_file(path)


def _boot_dump(qemu_path: str, profile: str, firmware_sha256: str, efi: Path, payload: Path,
               image_path: Path) -> None:
    qemu = common.command_identity([qemu_path, "--version"])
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
    print(f"boot_dump.v1 runner.firmware kind=ovmf sha256={firmware_sha256}")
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
        f"inject={format_value([name for name in os.environ.get('ZERO_TEST_INJECT', '').split(',') if name])} "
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


def _gdb_stub_available() -> bool:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            probe.bind(("127.0.0.1", 1234))
        except OSError:
            return False
    return True


def _firmware_input(
    arguments: argparse.Namespace,
) -> tuple[Path | None, prepared_input.PreparedInput | None]:
    manual_value = getattr(arguments, "ovmf", None)
    prepared = getattr(arguments, "prepared_input", None)
    if prepared is not None:
        import prepared_input
        if not isinstance(prepared, prepared_input.PreparedInput):
            raise ValueError("prepared firmware input is not a PreparedInput")
    if (manual_value is not None) == (prepared is not None):
        raise ValueError("manual and prepared firmware inputs are mutually exclusive")
    if manual_value is not None:
        return Path(manual_value), None
    return None, prepared


def _read_helper_verification(path: Path) -> dict[str, str]:
    try:
        encoded = path.read_bytes()
        result = json.loads(encoded.decode("ascii"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise RuntimeError("QEMU helper verification result is unavailable or invalid") from error
    expected_keys = {
        "schema", "preparation_record_identity", "resource_identity", "qemu_argv_identity",
    }
    if not isinstance(result, dict) or set(result) != expected_keys:
        raise RuntimeError("QEMU helper verification result is not closed")
    if json.dumps(result, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii") \
            + b"\n" != encoded:
        raise RuntimeError("QEMU helper verification result is not canonical")
    if result.get("schema") != "scaffold.qemu-prepared-input-verification.v1" \
            or any(
                not isinstance(result.get(key), str)
                or re.fullmatch(r"[0-9a-f]{64}", result[key]) is None
                for key in ("preparation_record_identity", "qemu_argv_identity")
            ):
        raise RuntimeError("QEMU helper verification result identity is invalid")
    if not isinstance(result.get("resource_identity"), str):
        raise RuntimeError("QEMU helper verification ResourceIdentity is invalid")
    return result


def run(arguments: argparse.Namespace) -> int:
    qemu_path = str(arguments.qemu_path)
    try:
        ovmf, prepared = _firmware_input(arguments)
    except ValueError as error:
        print(f"QEMU integration: {error}", file=sys.stderr)
        return 1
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
    required_files = (source_manifest, source_payload, source_efi) \
        if ovmf is None else (source_manifest, source_payload, source_efi, ovmf)
    if not all(path.is_file() for path in required_files):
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
        iterations, seed, injections, profile, terminal_policy, payload_id, payload_size, payload_digest = values
        if payload_id != integration_manifest.PAYLOAD_ID or payload_digest != payload_hash \
                or payload_size != payload_path.stat().st_size:
            raise RuntimeError("QEMU integration runtime payload identity mismatch")
        os.environ.update({
            "ZERO_TEST_MANIFEST_SHA256": manifest_hash,
            "ZERO_TEST_PAYLOAD_SHA256": payload_hash,
            "ZERO_TEST_ITERATIONS": str(iterations),
            "ZERO_TEST_SEED": str(seed),
            "ZERO_TEST_INJECT": ",".join(injections),
            "ZERO_QEMU_TEST_PROFILE": profile,
            "ZERO_QEMU_TERMINAL_POLICY": terminal_policy,
        })

        image_result_path = os.environ.get("SCAFFOLD_IMAGE_RESULT")
        if image_result_path:
            image_result = image.verify_image_result(Path(image_result_path), private_esp / "efi")
            artifact = image_result["artifact"]
            if not isinstance(artifact, dict) or not isinstance(artifact.get("path"), str):
                raise RuntimeError("QEMU integration image result artifact is invalid")
            image_path = Path(artifact["path"])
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
        shutil.copyfile(manifest_path, run_dir / "active-manifest.mf")
        shutil.copyfile(payload_path, run_dir / "active-payload.bin")
        if ovmf is not None:
            firmware_sha256 = _sha(ovmf)
        else:
            assert prepared is not None
            firmware_sha256 = prepared.resource_identity.sha256
        _boot_dump(qemu_path, profile, firmware_sha256, efi, payload_path, image_path)

        qmp = run_dir / "qmp.sock"
        qmp_journal = run_dir / "qmp.jsonl"
        attempt_journal_path = run_dir / "attempt.jsonl"
        timeout_marker = run_dir / "host-timeout"
        serial = run_dir / "serial.log"
        qemu_log = run_dir / "qemu.log"
        requested_attempt = os.environ.get("SCAFFOLD_ATTEMPT_UUID")
        if requested_attempt:
            attempt = AttemptJournal(attempt_journal_path, requested_attempt)
            attempt.append(
                "attempt-created", transaction="debug", profile=profile,
                build_identity=os.environ.get("SCAFFOLD_BUILD_IDENTITY", "unavailable"),
                artifact_set_identity=os.environ.get(
                    "SCAFFOLD_ARTIFACT_SET_IDENTITY", "legacy-unbound"),
                run_spec_identity=os.environ.get(
                    "SCAFFOLD_RUN_SPEC_IDENTITY", "legacy-unbound"),
                boot_nonce={"status": "not-observed"},
                diagnostic_token={"status": "not-issued",
                                  "reason": "deadline-nmi-disabled"},
            )
        else:
            attempt = AttemptJournal.create(
                attempt_journal_path, transaction="debug", profile=profile,
                build_identity=os.environ.get("SCAFFOLD_BUILD_IDENTITY", "unavailable"),
                artifact_set_identity=os.environ.get(
                    "SCAFFOLD_ARTIFACT_SET_IDENTITY", "legacy-unbound"),
                run_spec_identity=os.environ.get(
                    "SCAFFOLD_RUN_SPEC_IDENTITY", "legacy-unbound"),
                boot_nonce={"status": "not-observed"},
                diagnostic_token={"status": "not-issued",
                                  "reason": "deadline-nmi-disabled"},
            )
        if ovmf is not None:
            firmware_path = str(ovmf)
        else:
            assert prepared is not None
            firmware_path = f"/proc/self/fd/{prepared.firmware_fd}"
        qemu_argv = [
            qemu_path,
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={firmware_path}",
            "-drive", f"if=virtio,file={image_path},format=raw,readonly=on",
            "-machine", f"q35,accel={accel}",
            "-device", "intel-iommu,aw-bits=39,intremap=off,caching-mode=off,device-iotlb=off",
            "-vga", "std", "-net", "none",
            "-smp", str(smp), "-display", "none", "-monitor", "none", "-no-reboot",
            "-cpu", cpu, "-chardev", f"file,id=serial0,path={serial}",
            "-serial", "chardev:serial0", "-chardev", "null,id=serial1",
            "-serial", "chardev:serial1", "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
            "-qmp", f"unix:{qmp},server=on,wait=off",
        ]
        if profile in ("vtd-fault-only", "vtd-fault-fatal-only"):
            ahci_disk = run_dir / "vtd-ahci.img"
            with ahci_disk.open("wb") as disk:
                disk.truncate(1024 * 1024)
            qemu_argv.extend([
                "-device", "ich9-ahci,id=vtd-ahci",
                "-drive", f"id=vtd-ahci-disk,if=none,format=raw,file={ahci_disk}",
                "-device", "ide-hd,drive=vtd-ahci-disk,bus=vtd-ahci.0",
            ])
        elif profile == "xhci-probe-only":
            # OVMF may place qemu-xhci's 64-bit BAR above 4 GiB; this OVMF/Zero
            # boot path faults when probing that high MMIO BAR, so keep the
            # 64-bit window small and the BAR below 4 GiB for this lane.
            qemu_argv.extend(["-device", "qemu-xhci,id=zero-xhci"])
            qemu_argv.extend(["-fw_cfg", "name=opt/ovmf/X-PciMmio64Mb,string=0"])
        launch_gdb = terminal_policy == "hang-on-fault" \
            and os.environ.get("ZERO_LAUNCH_GDB_ON_FAULT") == "1"
        gdb_skip_reason = None
        if launch_gdb and _gdb_stub_available():
            qemu_argv.append("-s")
        elif launch_gdb:
            gdb_skip_reason = "port-in-use"
        resolved_qemu = shutil.which(qemu_path)
        if resolved_qemu is None:
            raise RuntimeError(f"configured QEMU executable is unavailable: {qemu_path}")
        attempt.append(
            "runner-prepared", qemu_path=qemu_path,
            qemu_resolved_path=str(Path(resolved_qemu).resolve()),
            qemu_argv_sha256=common.value_identity(qemu_argv),
            qmp_socket=str(qmp), serial=stream_identity(serial),
        )
        gdb_result = run_dir / "gdb-attach.txt"
        qemu_timeout = int(os.environ.get("ZERO_QEMU_TIMEOUT", "120"))
        helper = [sys.executable, str(Path(__file__).with_name("qemu_process.py")),
                   "--timeout", str(qemu_timeout), "--qmp", str(qmp),
                   "--qmp-journal", str(qmp_journal),
                   "--attempt-id", attempt.attempt_uuid,
                   "--attempt-journal", str(attempt_journal_path),
                   "--attempt-serial", str(serial),
                   "--timeout-marker", str(timeout_marker), "--log", str(qemu_log)]
        helper_verification_path = run_dir / "helper-verification.json"
        helper_pass_fds: tuple[int, ...] = ()
        if prepared is not None:
            helper.extend((
                "--prepared-firmware-fd", str(prepared.firmware_fd),
                "--prepared-record-fd", str(prepared.record_fd),
                "--expected-record-identity", prepared.record_identity,
                "--expected-resource-identity", prepared.resource_identity.encode(),
                "--verification-result", str(helper_verification_path),
            ))
            helper_pass_fds = (prepared.firmware_fd, prepared.record_fd)
        if launch_gdb:
            helper.extend(("--serial", str(serial), "--symbols", os.environ["ZERO_SYMBOL_PATH"],
                           "--gdb-result", str(gdb_result)))
            if gdb_skip_reason:
                helper.extend(("--gdb-skip-reason", gdb_skip_reason))
        helper.extend(("--", *qemu_argv))
        result = common.run_command(helper, output_mode="live", execution_timeout=None if launch_gdb else qemu_timeout + 15,
                                    termination_timeout=15,
                                     start_new_session=not launch_gdb,
                                    process_group=0 if launch_gdb else None,
                                    foreground_terminal=launch_gdb,
                                     pass_fds=helper_pass_fds)
        qemu_status = result.exit_code
        helper_verification = _read_helper_verification(helper_verification_path) \
            if prepared is not None else None
        if prepared is not None:
            assert helper_verification is not None
            if helper_verification["resource_identity"] != prepared.resource_identity.encode():
                raise RuntimeError("QEMU helper verified an unexpected ResourceIdentity")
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
            "build_identity": os.environ.get("SCAFFOLD_BUILD_IDENTITY", "unavailable"),
            "qemu_path": qemu_path,
            "attempt_uuid": attempt.attempt_uuid,
            "attempt_journal_schema": ATTEMPT_JOURNAL_SCHEMA,
            "attempt_journal_sha256": _sha(attempt_journal_path),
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
            "qemu_version": common.command_identity([qemu_path, "--version"]),
            "qemu_accel": accel, "qemu_cpu": cpu, "qemu_smp": str(smp),
            "timeout_seconds": str(qemu_timeout), "profile": profile,
            "terminal_policy": terminal_policy,
            "seed": str(seed), "iterations": str(iterations),
            "inject": list(injections),
        }
        if ovmf is not None:
            receipt.update(ovmf_path=str(ovmf), ovmf_sha256=firmware_sha256)
        else:
            assert prepared is not None and helper_verification is not None
            receipt.update(
                firmware_owner="prepared-resource",
                firmware_identity=helper_verification["resource_identity"],
                firmware_preparation_identity=
                    helper_verification["preparation_record_identity"],
                qemu_argv_identity=helper_verification["qemu_argv_identity"],
            )
        symbol_path = os.environ.get("ZERO_SYMBOL_PATH")
        if symbol_path:
            receipt.update(symbol_path=symbol_path, symbol_sha256=_sha(Path(symbol_path)))
        if qmp_journal.is_file():
            receipt.update(qmp_journal_schema=QMP_JOURNAL_SCHEMA,
                           qmp_journal_sha256=_sha(qmp_journal))
        if launch_gdb:
            attach = gdb_result.read_text(encoding="utf-8").splitlines() if gdb_result.is_file() else []
            fields = dict(line.split("=", 1) for line in attach if "=" in line)
            if not fields and qemu_status == 1:
                fields = {"gdb_attach": "not-triggered", "reason": "test-pass"}
            receipt.update(
                gdb_attach=fields.get("gdb_attach", "skipped"),
                gdb_attach_reason=fields.get("reason", "supervisor-result-missing"),
            )
            force_preserve = force_preserve or fields.get("gdb_attach") != "not-triggered"
        (run_dir / "runner-receipt.txt").write_text(
            "".join(f"{key}={format_value(value)}\n" for key, value in receipt.items()),
            encoding="utf-8")
        status = integration_oracle.main([
            "--serial", str(serial), "--terminal", str(run_dir / "runner-terminal.txt"),
            "--timeout-marker", str(timeout_marker), "--qemu-status", str(qemu_status),
            "--expected-test-count", str(expected), "--qemu-smp", str(smp),
            "--timeout-seconds", str(qemu_timeout),
            "--terminal-policy", terminal_policy,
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
        if receipt_dir is not None and (run_dir / "runner-terminal.txt").is_file() \
                and (run_dir / "runner-receipt.txt").is_file():
            receipt_dir_created = not receipt_dir.exists()
            receipt_dir.mkdir(parents=True, exist_ok=True)
            if receipt_dir_created:
                common.fsync_directory(receipt_dir.parent)
            for name in ("runner-receipt.txt", "runner-terminal.txt", "serial.log",
                          "active-manifest.mf", "active-payload.bin", "qmp.jsonl",
                          "attempt.jsonl"):
                source = run_dir / name
                if source.is_file():
                    common.durable_copy(source, receipt_dir / name)
            common.durable_marker(receipt_dir / "receipt-complete")
        if (status != 0 or force_preserve) and preserve:
            try:
                _copy_failure(run_dir, Path(preserve))
            except OSError as error:
                print(f"QEMU integration: could not preserve evidence: {error}", file=sys.stderr)
        shutil.rmtree(run_dir, ignore_errors=True)


def run_internal(*, qemu_path: str, ovmf: Path | None = None,
                 prepared_firmware: prepared_input.PreparedInput | None = None,
                 source_esp: Path, efi: Path,
                 expected_test_count: int,
                 environment: dict[str, str], log_path: Path, output_mode: str,
                 symbols: Path) -> common.CommandResult:
    started = time.monotonic()
    previous = os.environ.copy()
    try:
        os.environ.update(environment)
        with log_path.open("w", encoding="utf-8") as log, contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
            status = run(argparse.Namespace(
                qemu_path=qemu_path, ovmf=ovmf, esp=str(source_esp),
                expected_test_count=expected_test_count, efi=str(efi),
                prepared_input=prepared_firmware,
            ))
    finally:
        os.environ.clear()
        os.environ.update(previous)
    return common.CommandResult(["internal", "integration-qemu"], status, time.monotonic() - started, False)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu-path", required=True)
    parser.add_argument("ovmf", type=Path)
    parser.add_argument("esp")
    parser.add_argument("expected_test_count", type=int)
    parser.add_argument("efi")
    return run(parser.parse_args(argv))


if __name__ == "__main__":
    signal.signal(signal.SIGHUP, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    raise SystemExit(main())
