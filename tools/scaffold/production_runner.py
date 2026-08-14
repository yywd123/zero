from __future__ import annotations

import argparse
import contextlib
import os
import shutil
import signal
import subprocess
import tempfile
import time
from pathlib import Path

import common
from dump_decode import DumpDecodeError, decode_dump
from qmp import QmpError, quit_qemu


MARKERS = {
    "ready": "zero: production init ready",
    "lifecycle": "zero: production lifecycle verified",
    "catalog": "zero: production experimental device catalog opened",
    "com2": "zero: production experimental COM2 claim verified",
    "com2-ready": "zero: production experimental COM2 driver READY verified",
    "com2-service": "zero: production experimental COM2 serial service verified",
}
COM2_PAYLOAD = b"uart-u2-pass\nuart-u3-pass\nuart-u4\n"


def _count(path: Path, marker: str) -> int:
    if not path.is_file():
        return 0
    return sum(1 for line in path.read_text(encoding="utf-8", errors="replace").splitlines()
               if line.strip().removeprefix("[0.000] ") == marker)


def _terminal_dump_reason(path: Path) -> str | None:
    if not path.is_file():
        return None
    try:
        dump = decode_dump(path.read_bytes())
    except (OSError, DumpDecodeError):
        return None
    reason = dump.get("reason")
    if not isinstance(reason, dict):
        return None
    value = reason.get("reason")
    return value if isinstance(value, str) else None


def _preserve(source: Path, destination: Path) -> None:
    temporary = destination.parent / f".{destination.name}.tmp.{os.getpid()}"
    if destination.exists():
        raise RuntimeError(f"evidence destination already exists: {destination}")
    shutil.rmtree(temporary, ignore_errors=True)
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(source, temporary)
    (temporary / "preservation-complete").touch()
    temporary.replace(destination)


def run(ovmf: Path, efi: Path, expected_hash: str, profile: str) -> int:
    if profile not in ("generic", "device-acceptance"):
        raise ValueError(f"invalid production init profile: {profile}")
    actual_hash = common.sha256_file(efi)
    if actual_hash != expected_hash:
        raise ValueError(f"production EFI hash mismatch: expected={expected_hash} artifact={actual_hash}")
    expected_devices = 1 if profile == "device-acceptance" else 0
    deny_all = os.environ.get("ZERO_PRODUCTION_REQUIRE_VTD_DENY_ALL") == "1"
    dmar = deny_all or os.environ.get("ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY") == "1"
    adapter = os.environ.get("ZERO_PRODUCTION_ADAPTER_REGRESSION") == "1"
    accel = os.environ.get("ZERO_QEMU_ACCEL", "tcg")
    cpu = os.environ.get("ZERO_QEMU_CPU", "max")
    smp = int(os.environ.get("ZERO_QEMU_SMP", "4"))
    timeout = int(os.environ.get("ZERO_QEMU_TIMEOUT", "60"))
    preserve = os.environ.get("ZERO_QEMU_PRESERVE_DIR")
    receipt_dir = os.environ.get("ZERO_QEMU_RECEIPT_DIR")
    run_dir = Path(tempfile.mkdtemp(prefix="zero-production-ready."))
    status = 1
    process = None
    try:
        esp = run_dir / "esp/efi/boot"
        esp.mkdir(parents=True)
        esp_efi = esp / "bootx64.efi"
        shutil.copyfile(efi, esp_efi)
        if common.sha256_file(esp_efi) != expected_hash:
            raise RuntimeError("production EFI private ESP hash mismatch")
        serial = run_dir / "serial.log"
        com2 = run_dir / "com2.log"
        qmp = run_dir / "qmp.sock"
        qemu = [
            "qemu-system-x86_64", "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={ovmf}",
            "-drive", f"file=fat:rw:{run_dir / 'esp'},format=raw",
            "-machine", f"q35,accel={accel}", "-vga", "std", "-net", "none", "-smp", str(smp),
            "-display", "none", "-monitor", "none", "-no-reboot", "-cpu", cpu,
            "-chardev", f"file,id=serial0,path={serial}", "-serial", "chardev:serial0",
            "-chardev", f"file,id=serial1,path={com2}", "-serial", "chardev:serial1",
            "-qmp", f"unix:{qmp},server=on,wait=off",
        ]
        if dmar:
            qemu[9:9] = ["-device", "intel-iommu,aw-bits=39,intremap=off,caching-mode=off,device-iotlb=off"]
        print(f"production EFI ready smoke: hash={expected_hash} accel={accel} cpu={cpu} smp={smp} timeout={timeout}s")
        process = subprocess.Popen(qemu, cwd=common.REPO_ROOT)
        deadline = time.monotonic() + timeout
        stable = 0
        terminal_reason = None
        while time.monotonic() < deadline:
            terminal_reason = _terminal_dump_reason(serial)
            if terminal_reason is not None:
                break
            if _count(serial, MARKERS["ready"]) == 1 and _count(serial, MARKERS["lifecycle"]) == 1:
                stable += 1
                if stable >= 2:
                    break
            else:
                stable = 0
            if process.poll() is not None:
                raise RuntimeError("production EFI exited before exact ready marker")
            time.sleep(1)
        else:
            (run_dir / "host-timeout").touch()
            raise RuntimeError(f"production EFI ready smoke timed out after {timeout}s")
        if terminal_reason is not None:
            quit_qemu(qmp, timeout=3)
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                raise RuntimeError("production EFI terminal dump QMP quit timed out")
            (run_dir / "runner-terminal.txt").write_text(
                f"qemu_status=0\nexit_reason={terminal_reason}\nrunner_exit_status=1\n",
                encoding="ascii",
            )
            raise RuntimeError(f"production EFI terminal failure: {terminal_reason}")
        expected_com2 = COM2_PAYLOAD if profile == "device-acceptance" else b""
        if com2.read_bytes() != expected_com2:
            raise RuntimeError("production EFI COM2 output mismatch")
        required = ("catalog", "com2", "com2-ready", "com2-service")
        if any(_count(serial, MARKERS[key]) != expected_devices for key in required):
            raise RuntimeError("production EFI device marker mismatch")
        if _count(serial, "zero: unauthorized child debug marker") != 0:
            raise RuntimeError("production EFI unauthorized child marker appeared")
        if dmar:
            serial_text = serial.read_text(errors="replace")
            required_vtd = (
                "guest.dmar parsed=1",
                "guest.iommu implementation=deny-all state=active" if deny_all
                    else "guest.iommu implementation=capability-only",
                "translation=enabled" if deny_all else "translation=disabled",
                "guest.vtd_unit index=0",
                "guest.vtd_plan state=active" if deny_all else "guest.vtd_plan state=ready",
                "guest.cache line_bytes=",
            )
            if not all(token in serial_text for token in required_vtd):
                raise RuntimeError("production EFI VT-d boot dump mismatch")
            if deny_all:
                required_receipt = (
                    "guest.vtd_receipt state=active",
                    "fault_attempted=00000001 fault_ready=00000001",
                    "root_committed=00000001 root_installed=00000001",
                    "te_command=00000001 te_first=00000001 te_final=00000001 quarantine=0",
                )
                if not all(token in serial_text for token in required_receipt):
                    raise RuntimeError("production EFI deny-all receipt mismatch")
                if "translation=disabled" in serial_text \
                        or "implementation=capability-only" in serial_text:
                    raise RuntimeError("production EFI deny-all evidence crossed lane boundary")
        quit_qemu(qmp, timeout=3)
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            raise RuntimeError("production EFI QMP quit timed out")
        if process.returncode != 0:
            raise RuntimeError(f"production EFI QMP quit returned status={process.returncode}")
        (run_dir / "runner-terminal.txt").write_text(
            "qemu_status=0\nexit_reason=pass\nrunner_exit_status=0\n", encoding="ascii")
        status = 0
    except (OSError, QmpError, RuntimeError, ValueError) as error:
        print(f"production EFI: {error}", file=os.sys.stderr)
        return 1
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
        if receipt_dir and (run_dir / "runner-terminal.txt").is_file():
            destination = Path(receipt_dir)
            destination.mkdir(parents=True, exist_ok=True)
            if not (run_dir / "runner-receipt.txt").exists():
                (run_dir / "runner-receipt.txt").write_text(
                    "schema=scaffold.runner.v1\nkind=production\nprofile=" + profile + "\n"
                    f"oracle={'vtd-deny-all' if deny_all else 'capability-only'}\n"
                    f"run_spec_identity={os.environ.get('SCAFFOLD_RUN_SPEC_IDENTITY', 'legacy-unbound')}\n"
                    f"artifact_set_identity={os.environ.get('SCAFFOLD_ARTIFACT_SET_IDENTITY', 'legacy-unbound')}\n"
                    f"ovmf_path={ovmf}\novmf_sha256={common.sha256_file(ovmf)}\n"
                    f"efi_path={efi}\nefi_sha256={expected_hash}\nprivate_esp_efi={run_dir / 'esp/efi/boot/bootx64.efi'}\n"
                    f"private_esp_sha256={expected_hash}\nqemu_version={common.command_identity(['qemu-system-x86_64', '--version'])}\n"
                    f"qemu_accel={accel}\nqemu_cpu={cpu}\nqemu_smp={smp}\ntimeout_seconds={timeout}\n",
                    encoding="utf-8")
            for name in ("runner-receipt.txt", "runner-terminal.txt"):
                shutil.copyfile(run_dir / name, destination / name)
            (destination / "receipt-complete").touch()
        if status != 0 and preserve:
            _preserve(run_dir, Path(preserve))
        shutil.rmtree(run_dir, ignore_errors=True)


def run_internal(*, ovmf: Path, efi: Path, expected_hash: str, profile: str,
                 environment: dict[str, str], log_path: Path, output_mode: str) -> common.CommandResult:
    started = time.monotonic()
    previous = os.environ.copy()
    try:
        os.environ.update(environment)
        with log_path.open("w", encoding="utf-8") as log, contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
            status = run(ovmf, efi, expected_hash, profile)
    finally:
        os.environ.clear()
        os.environ.update(previous)
    return common.CommandResult(["internal", "production-efi-ready"], status, time.monotonic() - started, False)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("ovmf", type=Path)
    parser.add_argument("efi", type=Path)
    parser.add_argument("expected_hash")
    parser.add_argument("profile")
    return run(*vars(parser.parse_args(argv)).values())


if __name__ == "__main__":
    signal.signal(signal.SIGHUP, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    raise SystemExit(main())
