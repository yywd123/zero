from __future__ import annotations

import argparse
import contextlib
import json
import os
import re
import shutil
import signal
import subprocess
import tempfile
import time
import sys
from pathlib import Path
from typing import TYPE_CHECKING

import common
import prepare_model
from attempt_journal import ATTEMPT_JOURNAL_SCHEMA, AttemptJournal, process_start_identity, stream_identity
from dump_decode import decode_dump
from qmp import QMP_JOURNAL_SCHEMA, CommandOutcome, QmpError, QmpSession, quit_qemu
from structured_kv import format_value

if TYPE_CHECKING:
    import prepared_input


MARKERS = {
    "ready": "zero: production init ready",
    "lifecycle": "zero: production lifecycle verified",
    "catalog": "zero: production experimental device catalog opened",
    "com2": "zero: production experimental COM2 claim verified",
    "com2-ready": "zero: production experimental COM2 driver READY verified",
    "com2-service": "zero: production experimental COM2 serial service verified",
}
COM2_PAYLOAD = b"uart-u2-pass\nuart-u3-pass\nuart-u4\n"
EXPECTED_OUTCOMES = {
    "pass", "init-fail", "kernel-fatal", "com2-mismatch", "qmp-unknown", "timeout",
    "deadline-nmi",
}
DIAGNOSTIC_EXPECTED_OUTCOME = "deadline-nmi"
HELPER_TERMINATION_WAIT_SECONDS = 15


def _unavailable_live_capture() -> dict[str, str]:
    return {
        "host_capture": "unavailable",
        "qmp_stop_outcome": "unavailable",
        "qmp_stop_command_id": "unavailable",
        "qmp_stop_event": "not-observed",
        "qmp_status_outcome": "unavailable",
        "qmp_status_command_id": "unavailable",
        "qmp_status": "unavailable",
    }


def _unavailable_gdb_capture() -> dict[str, str]:
    return {
        "gdb_batch_status": "unavailable",
        "gdb_batch_reason": "not-attempted",
        "gdb_batch_exit_status": "unavailable",
        "gdb_batch_threads": "unavailable",
        "gdb_batch_sha256": "unavailable",
    }


def _capture_gdb_batch(endpoint: Path, run_dir: Path,
                       timeout: float = 5.0) -> dict[str, str]:
    evidence = _unavailable_gdb_capture()
    gdb = shutil.which(os.environ.get("GDB", "gdb"))
    if gdb is None:
        evidence["gdb_batch_reason"] = "gdb-missing"
        return evidence
    if not endpoint.exists():
        evidence["gdb_batch_reason"] = "endpoint-missing"
        return evidence
    output_path = run_dir / "gdb-batch.log"
    argv = [
        gdb, "-q", "-nx", "--batch",
        "-ex", "set pagination off",
        "-ex", "set confirm off",
        "-ex", "set remotetimeout 2",
        "-ex", f"target remote {endpoint}",
        "-ex", "info threads",
        "-ex", "thread apply all info registers",
        "-ex", "detach",
    ]
    try:
        result = subprocess.run(
            argv, cwd=common.REPO_ROOT, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, timeout=timeout, check=False,
        )
        output = result.stdout
        exit_status = str(result.returncode)
        reason = "completed" if result.returncode == 0 else f"exit-{result.returncode}"
    except subprocess.TimeoutExpired as error:
        partial = error.stdout if isinstance(error.stdout, bytes) else b""
        output = partial + b"\ngdb-batch: timed out\n"
        exit_status = "timeout"
        reason = "timeout"
    except OSError as error:
        output = f"gdb-batch: launch failed: {error}\n".encode(
            "utf-8", errors="replace")
        exit_status = "unavailable"
        reason = "launch-failed"
    output_path.write_bytes(output)
    threads = len(re.findall(
        rb"(?m)^\s*\*?\s*\d+(?:\.\d+)?\s+Thread\s+", output))
    status = "complete" if exit_status == "0" and threads > 0 else "partial"
    evidence.update(
        gdb_batch_status=status,
        gdb_batch_reason=reason,
        gdb_batch_exit_status=exit_status,
        gdb_batch_threads=str(threads),
        gdb_batch_sha256=common.sha256_file(output_path),
    )
    return evidence


def _quiesce_live_vm(session: QmpSession, timeout: float = 1.0) -> dict[str, str]:
    """Attempt one QMP stop and confirm the resulting state without replaying it."""
    evidence = _unavailable_live_capture()
    stop = session.stop(timeout=timeout)
    evidence.update(
        host_capture="partial",
        qmp_stop_outcome=stop.outcome.value,
        qmp_stop_command_id=stop.id,
    )
    if not session.connected:
        try:
            session.reconnect(timeout=timeout)
        except (OSError, QmpError):
            return evidence
    status = session.query_status(timeout=timeout)
    observed = status.value.get("status") if status.accepted \
        and isinstance(status.value, dict) else None
    evidence.update(
        qmp_stop_event="observed" if any(
            event.get("event") == "STOP" for event in session.events) else "not-observed",
        qmp_status_outcome=status.outcome.value,
        qmp_status_command_id=status.id,
        qmp_status=observed if isinstance(observed, str) else "unavailable",
    )
    if status.accepted and observed == "paused":
        evidence["host_capture"] = "post-event-quiescent"
    return evidence


def _terminal_dump(path: Path) -> dict[str, object] | None:
    if not path.is_file():
        return None
    data = path.read_bytes()
    if data.count(b"zero.dump.envelope.v1 begin ") != 1 \
            or data.count(b"zero.dump.envelope.v1 end") != 1:
        return None
    return decode_dump(data)


def _section(dump: dict[str, object], schema: str) -> dict[str, object]:
    sections = dump.get("sections")
    if isinstance(sections, list):
        matches = [section for section in sections
                   if isinstance(section, dict) and section.get("schema") == schema]
        if len(matches) == 1:
            return matches[0]
    raise RuntimeError(f"production completion requires exactly one {schema} section")


def _ring_text(dump: dict[str, object]) -> str:
    payload = _section(dump, "zero.dump.ring.v1").get("payload")
    if not isinstance(payload, bytes):
        raise RuntimeError("production completion ring payload is unavailable")
    return payload.decode("utf-8", errors="replace")


def _count_text(text: str, marker: str) -> int:
    return sum(1 for line in text.splitlines()
               if re.sub(r"^\[\s*\d+\.\d+\]\s+", "", line.strip()) == marker)


def _validate_vtd_messages(dump: dict[str, object], deny_all: bool) -> None:
    records = _section(dump, "zero.dump.messages.v1").get("message_records")
    if not isinstance(records, list):
        raise RuntimeError("production EFI VT-d message records are unavailable")
    by_message: dict[int, list[dict[str, object]]] = {}
    for record in records:
        if not isinstance(record, dict) or not isinstance(record.get("message"), int):
            raise RuntimeError("production EFI VT-d message record is malformed")
        by_message.setdefault(record["message"], []).append(record)

    required = {0x102, 0x105, 0x106, 0x107, 0x108, 0x109}
    if deny_all:
        required.update((0x10a, 0x10b))
    if any(message not in by_message for message in required):
        raise RuntimeError("production EFI VT-d message set is incomplete")

    iommu = by_message[0x106]
    plans = by_message[0x107]
    if len(iommu) != 1 or len(plans) != 1:
        raise RuntimeError("production EFI VT-d message set is ambiguous")
    expected_iommu = (5, 5, 2) if deny_all else (3, 1, 1)
    observed_iommu = tuple(int(str(iommu[0][field]), 16)
                           for field in ("arg0", "arg1", "arg3"))
    expected_plan = 2 if deny_all else 1
    if observed_iommu != expected_iommu \
            or int(str(plans[0]["arg0"]), 16) != expected_plan:
        raise RuntimeError("production EFI VT-d message lane mismatch")


def _validate_com2(data: bytes, profile: str) -> None:
    guest_lines = b"\n".join(
        line for line in data.splitlines() if line.startswith(b"uart-")
    )
    if guest_lines:
        guest_lines += b"\n"
    expected = COM2_PAYLOAD if profile == "device-acceptance" else b""
    if guest_lines != expected:
        raise RuntimeError("production EFI COM2 output mismatch")


def _validate_completion(dump: dict[str, object], profile: str) -> str:
    envelope = dump.get("envelope")
    observed = (
        envelope.get("kind"), envelope.get("reason")
    ) if isinstance(envelope, dict) else ("malformed", "malformed")
    if observed != ("completion", "production-acceptance"):
        raise RuntimeError(
            f"production EFI terminal failure: {observed[0]}/{observed[1]}"
        )
    fields = _section(dump, "zero.dump.production.v1").get("fields")
    if not isinstance(fields, dict) or fields.get("profile") != profile:
        raise RuntimeError("production completion profile mismatch")
    return _ring_text(dump)


def _validate_failure_dump(dump: dict[str, object], expected: str) -> None:
    """Identify an organic-fatal terminal type for control-flow branching.

    Precise panic-text and ring-marker assertions are declared in each
    profile's toml conditions (dump-text.v1); the negative profiles run through
    the debug backend where those conditions are authoritative.  The runner
    only needs to confirm the terminal is an organic fatal so it takes the
    failure control-flow path (quit, write expected-* exit reason).
    """
    envelope = dump.get("envelope")
    observed = (
        envelope.get("kind"), envelope.get("reason")
    ) if isinstance(envelope, dict) else ("malformed", "malformed")
    if observed != ("fatal", "panic"):
        raise RuntimeError(
            f"production failure expected fatal/panic, observed {observed[0]}/{observed[1]}"
        )
    sections = dump.get("sections")
    if not isinstance(sections, list) or any(
            isinstance(section, dict)
            and section.get("schema") == "zero.dump.production.v1"
            for section in sections):
        raise RuntimeError("production failure unexpectedly carried completion evidence")
    if expected not in ("init-fail", "kernel-fatal"):
        raise RuntimeError(f"unsupported production failure expectation: {expected}")


def _validate_diagnostic_dump(dump: dict[str, object]) -> str:
    """Identify a diagnostic snapshot terminal type for control-flow branching.

    The shared decoder has already validated the closed kind/reason/entry/origin
    combination and unique diagnostic primary section. The runner confirms that
    typed classification before entering the expected-deadline-nmi path.
    """
    envelope = dump.get("envelope")
    observed = (
        envelope.get("kind"), envelope.get("reason")
    ) if isinstance(envelope, dict) else ("malformed", "malformed")
    if observed != ("diagnostic", "nmi-snapshot"):
        raise RuntimeError(
            "production deadline NMI expected diagnostic/nmi-snapshot, "
            f"observed {observed[0]}/{observed[1]}"
        )
    sections = dump.get("sections")
    if not isinstance(sections, list) or any(
            isinstance(section, dict)
            and section.get("schema") == "zero.dump.production.v1"
            for section in sections):
        raise RuntimeError("production deadline NMI carried completion evidence")
    return _ring_text(dump)


def _quit_and_wait(process: subprocess.Popen[bytes], qmp: Path,
                   qmp_journal: Path, attempt: AttemptJournal,
                   attempt_journal_path: Path) -> int:
    quit_qemu(qmp, timeout=3, journal_path=qmp_journal,
              attempt_id=attempt.attempt_uuid,
              attempt_journal_path=attempt_journal_path)
    try:
        process.wait(timeout=10)
    except subprocess.TimeoutExpired as error:
        raise RuntimeError("production EFI QMP quit timed out") from error
    if process.returncode != 0:
        raise RuntimeError(f"production EFI QMP quit returned status={process.returncode}")
    return process.returncode


def _deadline_nmi(
    process: subprocess.Popen[bytes],
    qmp: Path,
    qmp_journal: Path,
    serial: Path,
    attempt: AttemptJournal,
    attempt_journal_path: Path,
    run_dir: Path,
    diagnostic_deadline: float,
    live_capture: dict[str, str],
    gdb_endpoint: Path,
    gdb_capture: dict[str, str],
    expected_threads: int,
) -> int:
    """Run the observation-deadline NMI diagnostic flow and return runner status.

    Durable diagnostic intent is published before the inject-nmi side effect,
    the diagnostic snapshot is awaited within a bounded deadline, and the
    outcome is classified per the silent-boot degradation matrix.  A
    diagnostic snapshot can only be evidence (never guest PASS).
    """
    session = QmpSession(qmp, timeout=3, journal_path=qmp_journal,
                         attempt_id=attempt.attempt_uuid,
                         attempt_journal_path=attempt_journal_path)
    try:
        session.connect()
        injection = session.inject_nmi(serial_path=serial)
    except (OSError, QmpError) as error:
        print(f"production EFI: deadline NMI QMP setup failed: {error}",
              file=os.sys.stderr)
        (run_dir / "runner-terminal.txt").write_text(
            f"qemu_status={process.returncode if process.returncode is not None else 'unknown'}\n"
            "exit_reason=qmp-unavailable\n"
            "runner_exit_status=1\n", encoding="ascii")
        return 1
    diagnostic: dict[str, object] | None = None
    while time.monotonic() < diagnostic_deadline:
        diagnostic = _terminal_dump(serial)
        if diagnostic is not None:
            break
        if process.poll() is not None:
            break
        time.sleep(1)
    if injection.outcome is CommandOutcome.REJECTED:
        exit_reason, runner_status = "qmp-rejected", 1
    elif injection.outcome is CommandOutcome.UNKNOWN:
        exit_reason, runner_status = "qmp-unknown-diagnostic", 1
    elif process.poll() is not None:
        exit_reason, runner_status = "exited", 1
    elif diagnostic is None:
        exit_reason, runner_status = "no-dump", 1
    else:
        try:
            _validate_diagnostic_dump(diagnostic)
        except RuntimeError as error:
            print(f"production EFI: {error}", file=os.sys.stderr)
            exit_reason, runner_status = "diagnostic-invalid", 1
        else:
            exit_reason, runner_status = "expected-deadline-nmi", 0
    if process.poll() is None and diagnostic is None:
        try:
            live_capture.update(_quiesce_live_vm(session))
        except (OSError, QmpError):
            pass
        if live_capture["host_capture"] == "post-event-quiescent":
            gdb_capture.update(_capture_gdb_batch(
                gdb_endpoint, run_dir, expected_threads))
    cleanup_error: BaseException | None = None
    try:
        result = session.quit(timeout=3)
        if not result.accepted:
            raise QmpError(f"QMP quit was {result.outcome.value}")
        session.close()
        process.wait(timeout=10)
    except (OSError, QmpError, subprocess.TimeoutExpired) as error:
        cleanup_error = error
    qemu_status = process.returncode if process.returncode is not None else "unknown"
    (run_dir / "runner-terminal.txt").write_text(
        f"qemu_status={qemu_status}\n"
        f"exit_reason={exit_reason}\n"
        f"runner_exit_status={runner_status}\n",
        encoding="ascii")
    if cleanup_error is not None:
        raise RuntimeError(
            f"production EFI deadline NMI shutdown failed: {cleanup_error}") from cleanup_error
    return runner_status


def _preserve(source: Path, destination: Path) -> None:
    temporary = destination.parent / f".{destination.name}.tmp.{os.getpid()}"
    if destination.exists():
        raise RuntimeError(f"evidence destination already exists: {destination}")
    shutil.rmtree(temporary, ignore_errors=True)
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(source, temporary)
    (temporary / "preservation-complete").touch()
    temporary.replace(destination)


def _read_helper_verification(path: Path) -> dict[str, str]:
    try:
        encoded = path.read_bytes()
        result = json.loads(encoded.decode("ascii"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise RuntimeError("QEMU helper verification result is unavailable or invalid") from error
    expected = {
        "schema", "preparation_record_identity", "resource_identity", "qemu_argv_identity",
    }
    if not isinstance(result, dict) or set(result) != expected \
            or result.get("schema") != "scaffold.qemu-prepared-input-verification.v1" \
            or any(
                not isinstance(result.get(key), str)
                or re.fullmatch(r"[0-9a-f]{64}", str(result[key])) is None
                for key in ("preparation_record_identity", "qemu_argv_identity")
            ) \
            or not isinstance(result.get("resource_identity"), str):
        raise RuntimeError("QEMU helper verification result is not closed")
    canonical = json.dumps(
        result, sort_keys=True, separators=(",", ":"), ensure_ascii=True,
    ).encode("ascii") + b"\n"
    if encoded != canonical:
        raise RuntimeError("QEMU helper verification result is not canonical")
    try:
        prepare_model.parse_resource_identity(result["resource_identity"])
    except prepare_model.PrepareModelError as error:
        raise RuntimeError("QEMU helper verification ResourceIdentity is invalid") from error
    return result


def _prepared_qemu_helper(
    prepared: prepared_input.PreparedInput,
    *,
    qmp: Path,
    qmp_journal: Path,
    attempt_uuid: str,
    attempt_journal: Path,
    serial: Path,
    timeout_marker: Path,
    log: Path,
    timeout_seconds: int,
    verification_result: Path,
    qemu: list[str],
) -> tuple[list[str], tuple[int, int]]:
    helper = [
        sys.executable, str(Path(__file__).with_name("qemu_process.py")),
        "--timeout", str(timeout_seconds),
        "--qmp", str(qmp), "--qmp-journal", str(qmp_journal),
        "--attempt-id", attempt_uuid,
        "--attempt-journal", str(attempt_journal),
        "--attempt-serial", str(serial),
        "--timeout-marker", str(timeout_marker),
        "--log", str(log),
        "--prepared-firmware-fd", str(prepared.firmware_fd),
        "--prepared-record-fd", str(prepared.record_fd),
        "--expected-record-identity", prepared.record_identity,
        "--expected-resource-identity", prepared.resource_identity.encode(),
        "--verification-result", str(verification_result),
        "--", *qemu,
    ]
    return helper, (prepared.firmware_fd, prepared.record_fd)


def _terminate_helper(process: subprocess.Popen[bytes]) -> None:
    process.terminate()
    try:
        process.wait(timeout=HELPER_TERMINATION_WAIT_SECONDS)
    except subprocess.TimeoutExpired:
        process.kill()
        try:
            process.wait(timeout=HELPER_TERMINATION_WAIT_SECONDS)
        except subprocess.TimeoutExpired as kill_timeout:
            raise RuntimeError("production QEMU helper did not exit after kill") \
                from kill_timeout


def _finalize_helper(
    process: subprocess.Popen[bytes] | None,
    terminal_path: Path,
    primary_interrupt: KeyboardInterrupt | None,
) -> BaseException | None:
    cleanup_error: BaseException | None = None
    if process is not None and process.poll() is None:
        try:
            _terminate_helper(process)
        except BaseException as error:
            cleanup_error = error
    if primary_interrupt is not None or cleanup_error is not None:
        qemu_status = process.returncode if process is not None \
            and process.returncode is not None else "unknown"
        try:
            terminal_path.write_text(
                f"qemu_status={qemu_status}\n"
                f"exit_reason={'host-interrupt' if cleanup_error is None else 'runner-error'}\n"
                f"runner_exit_status={130 if cleanup_error is None else 1}\n",
                encoding="ascii",
            )
        except OSError as error:
            if cleanup_error is None:
                cleanup_error = error
    return cleanup_error


def _raise_helper_cleanup_failure(
    cleanup_error: BaseException,
    primary_interrupt: KeyboardInterrupt | None,
) -> None:
    failure = RuntimeError(
        f"production EFI helper cleanup failed: {cleanup_error}")
    if primary_interrupt is not None:
        raise failure from primary_interrupt
    raise failure from cleanup_error


def run(
    qemu_path: str,
    ovmf: Path | None,
    efi: Path,
    expected_hash: str,
    profile: str,
    *,
    prepared_firmware: prepared_input.PreparedInput | None = None,
) -> int:
    if profile not in ("generic", "device-acceptance"):
        raise ValueError(f"invalid production init profile: {profile}")
    if (ovmf is None) == (prepared_firmware is None):
        raise ValueError("manual and prepared production firmware are mutually exclusive")
    actual_hash = common.sha256_file(efi)
    if actual_hash != expected_hash:
        raise ValueError(f"production EFI hash mismatch: expected={expected_hash} artifact={actual_hash}")
    expected_devices = 1 if profile == "device-acceptance" else 0
    expected_outcome = os.environ.get("ZERO_PRODUCTION_EXPECT", "pass")
    if expected_outcome not in EXPECTED_OUTCOMES:
        raise ValueError(f"invalid production expected outcome: {expected_outcome}")
    diagnostic_token_reason = (
        "deadline-nmi-pending" if expected_outcome == DIAGNOSTIC_EXPECTED_OUTCOME
        else "deadline-nmi-disabled")
    deny_all = os.environ.get("ZERO_PRODUCTION_REQUIRE_VTD_DENY_ALL") == "1"
    dmar = deny_all or os.environ.get("ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY") == "1"
    adapter = os.environ.get("ZERO_PRODUCTION_ADAPTER_REGRESSION") == "1"
    accel = os.environ.get("ZERO_QEMU_ACCEL", "tcg")
    cpu = os.environ.get("ZERO_QEMU_CPU", "max")
    smp = int(os.environ.get("ZERO_QEMU_SMP", "4"))
    timeout = int(os.environ.get("ZERO_QEMU_TIMEOUT", "60"))
    diagnostic_timeout = int(os.environ.get("ZERO_QEMU_DIAGNOSTIC_DEADLINE", "15"))
    preserve = os.environ.get("ZERO_QEMU_PRESERVE_DIR")
    receipt_dir = os.environ.get("ZERO_QEMU_RECEIPT_DIR")
    run_dir = Path(tempfile.mkdtemp(prefix="zero-production-ready."))
    serial = run_dir / "serial.log"
    qmp = run_dir / "qmp.sock"
    gdb_endpoint = run_dir / "gdb.sock"
    qmp_journal = run_dir / "qmp.jsonl"
    attempt_journal_path = run_dir / "attempt.jsonl"
    attempt: AttemptJournal | None = None
    status = 1
    process = None
    qemu_started = False
    ovmf_sha256 = "unavailable"
    qemu_identity = "unavailable"
    helper_verification_path = run_dir / "helper-verification.json"
    helper_verification: dict[str, str] | None = None
    live_capture = _unavailable_live_capture()
    gdb_capture = _unavailable_gdb_capture()
    interrupted = False
    primary_interrupt: KeyboardInterrupt | None = None
    helper_cleanup_error: BaseException | None = None
    try:
        requested_attempt = os.environ.get("SCAFFOLD_ATTEMPT_UUID")
        if requested_attempt:
            attempt = AttemptJournal(attempt_journal_path, requested_attempt)
            attempt.append(
                "attempt-created", transaction="production-smoke", profile=profile,
                expected_outcome=expected_outcome,
                build_identity=os.environ.get("SCAFFOLD_BUILD_IDENTITY", "unavailable"),
                artifact_set_identity=os.environ.get(
                    "SCAFFOLD_ARTIFACT_SET_IDENTITY", "legacy-unbound"),
                run_spec_identity=os.environ.get(
                    "SCAFFOLD_RUN_SPEC_IDENTITY", "legacy-unbound"),
                boot_nonce={"status": "not-observed"},
                diagnostic_token={"status": "not-issued",
                                  "reason": diagnostic_token_reason},
            )
        else:
            attempt = AttemptJournal.create(
                attempt_journal_path, transaction="production-smoke", profile=profile,
                expected_outcome=expected_outcome,
                build_identity=os.environ.get("SCAFFOLD_BUILD_IDENTITY", "unavailable"),
                artifact_set_identity=os.environ.get(
                    "SCAFFOLD_ARTIFACT_SET_IDENTITY", "legacy-unbound"),
                run_spec_identity=os.environ.get(
                    "SCAFFOLD_RUN_SPEC_IDENTITY", "legacy-unbound"),
                boot_nonce={"status": "not-observed"},
                diagnostic_token={"status": "not-issued",
                                  "reason": diagnostic_token_reason},
            )
        esp = run_dir / "esp/efi/boot"
        esp.mkdir(parents=True)
        esp_efi = esp / "bootx64.efi"
        shutil.copyfile(efi, esp_efi)
        if common.sha256_file(esp_efi) != expected_hash:
            raise RuntimeError("production EFI private ESP hash mismatch")
        com2 = run_dir / "com2.log"
        if ovmf is not None:
            ovmf_sha256 = common.sha256_file(ovmf)
            firmware_path = str(ovmf)
        else:
            assert prepared_firmware is not None
            ovmf_sha256 = prepared_firmware.resource_identity.sha256
            firmware_path = f"/proc/self/fd/{prepared_firmware.firmware_fd}"
        qemu_identity = common.command_identity([qemu_path, "--version"])
        qemu = [
            qemu_path, "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={firmware_path}",
            "-drive", f"file=fat:rw:{run_dir / 'esp'},format=raw",
            "-machine", f"q35,accel={accel}", "-vga", "std", "-net", "none", "-smp", str(smp),
            "-display", "none", "-monitor", "none", "-no-reboot", "-cpu", cpu,
            "-chardev", f"file,id=serial0,path={serial}", "-serial", "chardev:serial0",
            "-chardev", f"file,id=serial1,path={com2}", "-serial", "chardev:serial1",
            "-qmp", f"unix:{qmp},server=on,wait=off",
            "-gdb", f"unix:{gdb_endpoint},server=on,wait=off",
        ]
        if dmar:
            qemu[9:9] = ["-device", "intel-iommu,aw-bits=39,intremap=off,caching-mode=off,device-iotlb=off"]
        resolved_qemu = shutil.which(qemu_path)
        if resolved_qemu is None:
            raise RuntimeError(f"configured QEMU executable is unavailable: {qemu_path}")
        attempt.append(
            "runner-prepared", qemu_path=qemu_path,
            qemu_resolved_path=str(Path(resolved_qemu).resolve()),
            qemu_argv_sha256=common.value_identity(qemu),
            qmp_socket=str(qmp), serial=stream_identity(serial),
        )
        print(f"production EFI ready smoke: hash={expected_hash} accel={accel} cpu={cpu} smp={smp} timeout={timeout}s")
        if prepared_firmware is None:
            process = subprocess.Popen(qemu, cwd=common.REPO_ROOT)
            attempt.append(
                "qemu-started", qemu_process=process_start_identity(process.pid, qemu),
                serial=stream_identity(serial),
            )
        else:
            helper, helper_fds = _prepared_qemu_helper(
                prepared_firmware,
                qmp=qmp, qmp_journal=qmp_journal,
                attempt_uuid=attempt.attempt_uuid,
                attempt_journal=attempt_journal_path, serial=serial,
                timeout_marker=run_dir / "qemu-helper-timeout",
                log=run_dir / "qemu.log",
                timeout_seconds=timeout + diagnostic_timeout + 60,
                verification_result=helper_verification_path,
                qemu=qemu,
            )
            process = subprocess.Popen(
                helper, cwd=common.REPO_ROOT,
                pass_fds=helper_fds,
            )
        qemu_started = True
        deadline = time.monotonic() + timeout
        completion: dict[str, object] | None = None
        while time.monotonic() < deadline:
            completion = _terminal_dump(serial)
            if completion is not None:
                break
            if process.poll() is not None:
                raise RuntimeError("production EFI exited before terminal completion")
            time.sleep(1)
        else:
            if expected_outcome == "deadline-nmi":
                runner_status = _deadline_nmi(
                    process, qmp, qmp_journal, serial, attempt,
                    attempt_journal_path, run_dir,
                    time.monotonic() + diagnostic_timeout, live_capture,
                    gdb_endpoint, gdb_capture, smp)
                status = 0 if runner_status == 0 else 1
                return status
            if expected_outcome != "timeout":
                (run_dir / "host-timeout").touch()
            cleanup_error: BaseException | None = None
            try:
                session = QmpSession(
                    qmp, timeout=3, journal_path=qmp_journal,
                    attempt_id=attempt.attempt_uuid,
                    attempt_journal_path=attempt_journal_path)
                session.connect()
                live_capture.update(_quiesce_live_vm(session))
                if live_capture["host_capture"] == "post-event-quiescent":
                    gdb_capture.update(_capture_gdb_batch(
                        gdb_endpoint, run_dir, smp))
                result = session.quit(timeout=3)
                if not result.accepted:
                    raise QmpError(f"QMP quit was {result.outcome.value}")
                session.close()
                process.wait(timeout=10)
            except (OSError, QmpError, subprocess.TimeoutExpired) as error:
                cleanup_error = error
            qemu_status = process.returncode if process.returncode is not None else "unknown"
            (run_dir / "runner-terminal.txt").write_text(
                f"qemu_status={qemu_status}\n"
                f"exit_reason={'expected-timeout' if expected_outcome == 'timeout' else 'timeout'}\n"
                f"runner_exit_status={0 if expected_outcome == 'timeout' else 1}\n",
                encoding="ascii")
            if cleanup_error is not None:
                raise RuntimeError(
                    f"production EFI ready smoke timed out after {timeout}s; "
                    f"QMP cleanup failed: {cleanup_error}") from cleanup_error
            if expected_outcome == "timeout":
                status = 0
                return status
            raise RuntimeError(f"production EFI ready smoke timed out after {timeout}s")
        assert completion is not None
        if expected_outcome == "timeout":
            raise RuntimeError("production timeout expectation observed a terminal dump")
        if expected_outcome in ("init-fail", "kernel-fatal"):
            _validate_failure_dump(completion, expected_outcome)
            _quit_and_wait(process, qmp, qmp_journal, attempt,
                           attempt_journal_path)
            (run_dir / "runner-terminal.txt").write_text(
                f"qemu_status=0\nexit_reason=expected-{expected_outcome}\n"
                "runner_exit_status=0\n", encoding="ascii")
            status = 0
            return status
        ring_text = _validate_completion(completion, profile)
        if expected_outcome not in ("pass", "com2-mismatch", "qmp-unknown"):
            raise RuntimeError("production failure expectation observed acceptance completion")
        required = ("catalog", "com2", "com2-ready", "com2-service")
        if _count_text(ring_text, MARKERS["ready"]) != 1 \
                or _count_text(ring_text, MARKERS["lifecycle"]) != 1:
            raise RuntimeError("production completion lacks exact final assertions")
        if any(_count_text(ring_text, MARKERS[key]) != expected_devices for key in required):
            raise RuntimeError("production EFI device marker mismatch")
        if _count_text(ring_text, "zero: unauthorized child debug marker") != 0:
            raise RuntimeError("production EFI unauthorized child marker appeared")
        if expected_outcome == "com2-mismatch":
            try:
                _validate_com2(com2.read_bytes(), profile)
            except RuntimeError as error:
                if str(error) != "production EFI COM2 output mismatch":
                    raise
            else:
                raise RuntimeError("production COM2 mismatch expectation unexpectedly matched")
        else:
            _validate_com2(com2.read_bytes(), profile)
        if dmar:
            _validate_vtd_messages(completion, deny_all)
        if expected_outcome == "qmp-unknown":
            try:
                quit_qemu(
                    qmp, timeout=3, journal_path=qmp_journal,
                    attempt_id=attempt.attempt_uuid,
                    attempt_journal_path=attempt_journal_path,
                    test_disconnect_after_send=True,
                )
            except QmpError as error:
                if "QMP quit was unknown" not in str(error):
                    raise
            else:
                raise RuntimeError("production QMP unknown expectation was accepted")
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                pass
            qemu_status = process.returncode if process.returncode is not None else "unknown"
            (run_dir / "runner-terminal.txt").write_text(
                f"qemu_status={qemu_status}\nexit_reason=expected-qmp-unknown\n"
                "runner_exit_status=0\n", encoding="ascii")
            status = 0
            return status
        _quit_and_wait(process, qmp, qmp_journal, attempt,
                       attempt_journal_path)
        (run_dir / "runner-terminal.txt").write_text(
            f"qemu_status=0\nexit_reason={'expected-com2-mismatch' if expected_outcome == 'com2-mismatch' else 'production-acceptance'}\n"
            "runner_exit_status=0\n",
            encoding="ascii")
        status = 0
    except KeyboardInterrupt as error:
        interrupted = True
        primary_interrupt = error
        raise
    except (OSError, QmpError, RuntimeError, ValueError) as error:
        if not (run_dir / "runner-terminal.txt").is_file():
            qemu_status = process.returncode if process is not None \
                and process.returncode is not None else "unknown"
            (run_dir / "runner-terminal.txt").write_text(
                f"qemu_status={qemu_status}\nexit_reason=runner-error\n"
                "runner_exit_status=1\n", encoding="ascii")
        print(f"production EFI: {error}", file=os.sys.stderr)
        return 1
    finally:
        helper_cleanup_error = _finalize_helper(
            process, run_dir / "runner-terminal.txt", primary_interrupt,
        )
        if attempt is not None and prepared_firmware is None:
            try:
                attempt.append(
                    "terminal-observed",
                    qemu_status=process.returncode if process is not None
                    and process.returncode is not None else "unknown",
                    serial=stream_identity(serial, include_hash=True),
                )
            except (OSError, RuntimeError) as error:
                print(f"production EFI: could not finalize attempt journal: {error}",
                      file=os.sys.stderr)
        try:
            if receipt_dir and attempt is not None and qemu_started \
                    and (run_dir / "runner-terminal.txt").is_file():
                destination = Path(receipt_dir)
                destination_created = not destination.exists()
                destination.mkdir(parents=True, exist_ok=True)
                if destination_created:
                    common.fsync_directory(destination.parent)
                if not (run_dir / "runner-receipt.txt").exists():
                    if prepared_firmware is not None:
                        helper_verification = _read_helper_verification(
                            helper_verification_path)
                        if helper_verification["resource_identity"] \
                                != prepared_firmware.resource_identity.encode() \
                                or helper_verification["preparation_record_identity"] \
                                != prepared_firmware.record_identity:
                            raise RuntimeError(
                                "QEMU helper verified an unexpected prepared firmware input")
                    receipt = {
                        "schema": "scaffold.runner.v1",
                        "kind": "production",
                        "profile": profile,
                        "expected_outcome": expected_outcome,
                        "oracle": "vtd-deny-all" if deny_all else "capability-only",
                        "run_spec_identity": os.environ.get(
                            "SCAFFOLD_RUN_SPEC_IDENTITY", "legacy-unbound"),
                        "artifact_set_identity": os.environ.get(
                            "SCAFFOLD_ARTIFACT_SET_IDENTITY", "legacy-unbound"),
                        "build_identity": os.environ.get(
                            "SCAFFOLD_BUILD_IDENTITY", "unavailable"),
                        "qemu_path": qemu_path,
                        "attempt_uuid": attempt.attempt_uuid,
                        "attempt_journal_schema": ATTEMPT_JOURNAL_SCHEMA,
                        "attempt_journal_sha256": common.sha256_file(
                            attempt_journal_path),
                        "ovmf_sha256": ovmf_sha256,
                        "efi_path": str(efi),
                        "efi_sha256": expected_hash,
                        "private_esp_efi": str(run_dir / "esp/efi/boot/bootx64.efi"),
                        "private_esp_sha256": expected_hash,
                        "qemu_version": qemu_identity,
                        "qemu_accel": accel,
                        "qemu_cpu": cpu,
                        "qemu_smp": str(smp),
                        "timeout_seconds": str(timeout),
                        **live_capture,
                        **gdb_capture,
                    }
                    if helper_verification is not None:
                        receipt.update(
                            firmware_owner="prepared-resource",
                            firmware_identity=helper_verification["resource_identity"],
                            firmware_preparation_identity=
                                helper_verification["preparation_record_identity"],
                            qemu_argv_identity=helper_verification["qemu_argv_identity"],
                        )
                    symbol_path = os.environ.get("ZERO_SYMBOL_PATH")
                    if symbol_path:
                        receipt.update(
                            symbol_path=symbol_path,
                            symbol_sha256=common.sha256_file(Path(symbol_path)),
                        )
                    if qmp_journal.is_file():
                        receipt.update(
                            qmp_journal_schema=QMP_JOURNAL_SCHEMA,
                            qmp_journal_sha256=common.sha256_file(qmp_journal),
                        )
                    (run_dir / "runner-receipt.txt").write_text(
                        "".join(f"{key}={format_value(value)}\n"
                                for key, value in receipt.items()), encoding="utf-8")
                for name in ("runner-receipt.txt", "runner-terminal.txt", "qmp.jsonl",
                             "attempt.jsonl", "gdb-batch.log"):
                    source = run_dir / name
                    if source.is_file():
                        common.durable_copy(source, destination / name)
                if serial.is_file():
                    common.durable_copy(serial, destination / serial.name)
                common.durable_marker(destination / "receipt-complete")
        except (OSError, TypeError, ValueError, RuntimeError) as error:
            print(f"production EFI: could not publish receipt: {error}",
                  file=os.sys.stderr)
            if not interrupted and helper_cleanup_error is None \
                    and isinstance(error, RuntimeError):
                raise
        if status != 0 and preserve:
            try:
                _preserve(run_dir, Path(preserve))
            except OSError as error:
                print(f"production EFI: could not preserve evidence: {error}",
                      file=os.sys.stderr)
        shutil.rmtree(run_dir, ignore_errors=True)
        if helper_cleanup_error is not None:
            _raise_helper_cleanup_failure(
                helper_cleanup_error, primary_interrupt,
            )
    return status


def run_internal(*, qemu_path: str, ovmf: Path | None = None,
                 prepared_firmware: prepared_input.PreparedInput | None = None,
                 efi: Path, expected_hash: str, profile: str,
                 environment: dict[str, str], log_path: Path, output_mode: str) -> common.CommandResult:
    started = time.monotonic()
    previous = os.environ.copy()
    try:
        os.environ.update(environment)
        with log_path.open("w", encoding="utf-8") as log, contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
            status = run(
                qemu_path, ovmf, efi, expected_hash, profile,
                prepared_firmware=prepared_firmware,
            )
    finally:
        os.environ.clear()
        os.environ.update(previous)
    return common.CommandResult(["internal", "production-efi-ready"], status, time.monotonic() - started, False)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu-path", required=True)
    parser.add_argument("ovmf", type=Path)
    parser.add_argument("efi", type=Path)
    parser.add_argument("expected_hash")
    parser.add_argument("profile")
    arguments = parser.parse_args(argv)
    return run(arguments.qemu_path, arguments.ovmf, arguments.efi,
               arguments.expected_hash, arguments.profile)


if __name__ == "__main__":
    signal.signal(signal.SIGHUP, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    raise SystemExit(main())
