from __future__ import annotations

import json
import re
import subprocess
import uuid
from pathlib import Path

from common import REPO_ROOT, sha256_file, utc_now, write_json
from dump_decode import DumpDecodeError, decode_dump, dump_json_value, format_dump
from serial import classify_debug_exit, parse_serial
from stacktrace import resolve_panic_callers
from structured_kv import StructuredKVError, parse_fields
import integration_manifest
from attempt_journal import ATTEMPT_JOURNAL_SCHEMA
from qmp import QMP_JOURNAL_SCHEMA


class ReceiptError(ValueError):
    pass


INTEGRATION_RECEIPT_COMMON = {
    "schema", "kind", "run_spec_identity", "artifact_set_identity",
    "build_identity", "qemu_path",
    "efi_path", "efi_sha256",
    "esp_efi_path", "esp_efi_sha256", "manifest_source_path", "manifest_source_sha256",
    "manifest_path", "manifest_sha256", "payload_id", "payload_size",
    "payload_source_path", "payload_source_sha256", "payload_path", "payload_sha256",
    "esp_image_path", "esp_image_sha256", "image_result_path", "image_spec_identity",
    "image_result_identity", "qemu_version", "qemu_accel", "qemu_cpu",
    "qemu_smp", "timeout_seconds", "profile", "terminal_policy", "seed", "iterations", "inject",
}
INTEGRATION_MANUAL_FIRMWARE = {"ovmf_path", "ovmf_sha256"}
INTEGRATION_PREPARED_FIRMWARE = {
    "firmware_owner", "firmware_identity", "firmware_preparation_identity",
    "qemu_argv_identity",
}
PREPARED_FIRMWARE_IDENTITY = re.compile(
    r"zero\+resource:v1/file/v1\?sha256=[0-9a-f]{64}&size=(0|[1-9][0-9]*)"
)
RECEIPT_REQUIRED = {
    "integration": INTEGRATION_RECEIPT_COMMON | INTEGRATION_MANUAL_FIRMWARE,
    "production": {
        "schema", "kind", "run_spec_identity", "artifact_set_identity",
        "build_identity", "qemu_path",
        "profile", "oracle", "ovmf_sha256", "efi_path", "efi_sha256",
        "private_esp_efi", "private_esp_sha256", "qemu_version", "qemu_accel", "qemu_cpu",
        "qemu_smp", "timeout_seconds", "expected_outcome",
    },
}
QMP_RECEIPT_FIELDS = {"qmp_journal_schema", "qmp_journal_sha256"}
ATTEMPT_RECEIPT_FIELDS = {
    "attempt_uuid", "attempt_journal_schema", "attempt_journal_sha256",
}
RECEIPT_OPTIONAL = {
    "symbol_path", "symbol_sha256", "gdb_attach", "gdb_attach_reason",
} | QMP_RECEIPT_FIELDS | ATTEMPT_RECEIPT_FIELDS | {
    "host_capture", "qmp_stop_outcome", "qmp_stop_command_id",
    "qmp_stop_event", "qmp_status_outcome", "qmp_status_command_id",
    "qmp_status",
    "gdb_batch_status", "gdb_batch_reason", "gdb_batch_exit_status",
    "gdb_batch_threads", "gdb_batch_sha256",
}
TERMINAL_TRANSPORT = {
    "transport_schema", "transport", "transport_fault", "transport_outcome",
    "transport_source", "terminal_envelope", "watchdog", "diagnostic_verdict",
}
TERMINAL_ALLOWED = {"qemu_status", "exit_reason", "runner_exit_status"} | TERMINAL_TRANSPORT
PRODUCTION_TERMINAL_REASONS = {
    "pass": "root-main-thread-exit",
    "init-fail": "expected-init-fail",
    "isolation-reject": "expected-isolation-reject",
    "kernel-fatal": "expected-kernel-fatal",
    "com2-mismatch": "expected-com2-mismatch",
    "qmp-unknown": "expected-qmp-unknown",
    "timeout": "expected-timeout",
    "deadline-nmi": "expected-deadline-nmi",
    "root-layout": "root-main-thread-exit",
    "root-terminal-facts": "root-main-thread-exit",
}
DIAGNOSTIC_NO_PASS_OUTCOMES = {"deadline-nmi"}


def capture_evidence(
    evidence_dir: Path,
    result_dir: Path,
    *,
    exit_code: int,
    timed_out: bool,
    run_id: str,
    profile: str,
    symbol_file: Path | None,
    receipt_dir: Path | None = None,
    run_spec_identity: str | None = None,
    artifact_set_identity: str | None = None,
) -> dict[str, object]:
    evidence_serial = evidence_dir / "serial.log"
    receipt_serial = receipt_dir / "serial.log" if receipt_dir else evidence_serial
    serial_path = receipt_serial if receipt_dir is not None else evidence_serial
    parsed = parse_serial(serial_path)
    dump = None
    boot_nonce: dict[str, object] = {"status": "not-observed"}
    semantic_input = {"kind": "serial", "schema": "scaffold.serial.v1"}
    if serial_path.is_file():
        try:
            parsed_dump = decode_dump(serial_path.read_bytes())
            dump = dump_json_value(parsed_dump)
            boot_nonce = _boot_nonce_from_dump(parsed_dump)
        except (OSError, DumpDecodeError):
            pass
        else:
            semantic_input = {
                "kind": "terminal_dump",
                "schema": "zero.dump.v1",
                "source": "serial",
            }
            write_json(result_dir / "dump.json", dump)
            (result_dir / "dump.txt").write_text(
                format_dump(parsed_dump), encoding="utf-8",
            )
    runner_timed_out = timed_out or (evidence_dir / "host-timeout").is_file()
    receipt_source = receipt_dir or evidence_dir
    runner = read_runner_receipt(
        receipt_source,
        run_spec_identity=run_spec_identity,
        artifact_set_identity=artifact_set_identity,
    )
    receipt = runner["receipt"]
    terminal = runner["terminal"]
    diagnostic_intent = runner["diagnostic_intent"]
    if boot_nonce["status"] != "not-observed" \
            and not isinstance(receipt.get("attempt_uuid"), str):
        raise ReceiptError("guest boot nonce has no attempt identity")
    runner_timed_out = runner_timed_out or terminal.get("exit_reason") == "timeout"
    active_manifest_path = receipt_source / "active-manifest.mf"
    active_payload_path = receipt_source / "active-payload.bin"
    qmp_journal_path = receipt_source / "qmp.jsonl"
    attempt_journal_path = receipt_source / "attempt.jsonl"
    qemu_status = terminal.get("qemu_status")
    debug_exit = (
        classify_debug_exit(int(qemu_status))
        if receipt.get("kind") == "integration" and qemu_status and qemu_status.isdigit()
        else None
    )
    bulk_preserved = (evidence_dir / "preservation-complete").is_file()
    capture = "partial" if bulk_preserved else "receipt" if serial_path.is_file() else "unavailable"
    symbol_file, symbol_state = _symbol_from_receipt(receipt, symbol_file)
    symbols = _resolve_panic_callers(parsed, symbol_file, result_dir)
    summary = {
        "schema": "scaffold.capture.v2",
        "run_id": run_id,
        "profile": profile,
        "captured_at": utc_now(),
        "capture": capture,
        "exit_code": exit_code,
        "runner_timed_out": runner_timed_out,
        "runner_receipt": receipt,
        "runner_terminal": terminal,
        "debug_exit": debug_exit,
        "serial": {
            "path": str(serial_path) if serial_path.is_file() else None,
            "bytes": parsed["bytes"],
            "sha256": sha256_file(serial_path) if serial_path.is_file() else None,
        },
        "active_manifest": {
            "path": str(active_manifest_path) if active_manifest_path.is_file() else None,
            "sha256": sha256_file(active_manifest_path)
            if active_manifest_path.is_file() else None,
        },
        "active_payload": {
            "path": str(active_payload_path) if active_payload_path.is_file() else None,
            "sha256": sha256_file(active_payload_path)
            if active_payload_path.is_file() else None,
        },
        "qmp_journal": {
            "path": str(qmp_journal_path) if qmp_journal_path.is_file() else None,
            "schema": receipt.get("qmp_journal_schema"),
            "sha256": sha256_file(qmp_journal_path)
            if qmp_journal_path.is_file() else None,
        },
        "attempt_journal": {
            "path": str(attempt_journal_path) if attempt_journal_path.is_file() else None,
            "schema": receipt.get("attempt_journal_schema"),
            "sha256": sha256_file(attempt_journal_path)
            if attempt_journal_path.is_file() else None,
            "attempt_uuid": receipt.get("attempt_uuid"),
        },
        "diagnostic_intent": diagnostic_intent,
        "boot_nonce": {
            **boot_nonce,
            "attempt_uuid": receipt.get("attempt_uuid")
            if boot_nonce["status"] != "not-observed" else None,
        },
        "semantic_input": semantic_input,
        "dump": dump,
        "parsed": parsed,
        "panic_symbols": symbols,
        "symbol_state": symbol_state,
        "host_quiescence": {
            "status": receipt.get("host_capture", "unavailable"),
            "stop_outcome": receipt.get("qmp_stop_outcome", "unavailable"),
            "stop_command_id": receipt.get("qmp_stop_command_id"),
            "stop_event": receipt.get("qmp_stop_event", "not-observed"),
            "status_outcome": receipt.get("qmp_status_outcome", "unavailable"),
            "status_command_id": receipt.get("qmp_status_command_id"),
            "qemu_status": receipt.get("qmp_status", "unavailable"),
        },
        "host_registers": _host_register_summary(receipt_source, receipt),
        "rerun": "see manifest command",
    }
    write_json(result_dir / "capture.json", summary)
    if (evidence_dir / "preservation-complete").is_file():
        write_json(evidence_dir / "capture.json", summary)
    return summary


def _boot_nonce_from_dump(parsed_dump: dict[str, object]) -> dict[str, object]:
    sections = parsed_dump["sections"]
    assert isinstance(sections, list)
    boot_section = next(
        section for section in sections
        if isinstance(section, dict)
        and section.get("schema") == "zero.dump.boot.v1")
    boot_fields = boot_section["fields"]
    assert isinstance(boot_fields, dict)
    return {
        "status": "observed" if boot_fields["status"] == "available"
        else "unavailable",
        "source": boot_fields["source"],
        "value": boot_fields["nonce"],
    }


def read_runner_receipt(
    receipt_dir: Path,
    *,
    expected_kind: str | None = None,
    run_spec_identity: str | None = None,
    artifact_set_identity: str | None = None,
) -> dict[str, dict[str, object]]:
    receipt = read_receipt(receipt_dir / "runner-receipt.txt")
    kind = receipt.get("kind")
    if kind not in RECEIPT_REQUIRED:
        raise ReceiptError(f"unsupported runner receipt kind: {kind}")
    if expected_kind and kind != expected_kind:
        raise ReceiptError(f"unexpected runner receipt kind: {kind}")
    if kind == "integration":
        manual_fields = INTEGRATION_MANUAL_FIRMWARE & receipt.keys()
        prepared_fields = INTEGRATION_PREPARED_FIRMWARE & receipt.keys()
        if manual_fields and prepared_fields:
            raise ReceiptError("integration firmware receipt mixes manual and prepared schemas")
        if manual_fields:
            required = INTEGRATION_RECEIPT_COMMON | INTEGRATION_MANUAL_FIRMWARE
            allowed = required | RECEIPT_OPTIONAL
        elif prepared_fields:
            required = INTEGRATION_RECEIPT_COMMON | INTEGRATION_PREPARED_FIRMWARE
            allowed = required | RECEIPT_OPTIONAL
        else:
            raise ReceiptError("integration firmware receipt schema is missing")
        _validate_keys(receipt, required, allowed)
        if prepared_fields:
            if receipt["firmware_owner"] != "prepared-resource" \
                    or not isinstance(receipt["firmware_identity"], str) \
                    or PREPARED_FIRMWARE_IDENTITY.fullmatch(
                        receipt["firmware_identity"],
                    ) is None \
                    or not isinstance(receipt["firmware_preparation_identity"], str) \
                    or re.fullmatch(
                        r"[0-9a-f]{64}", receipt["firmware_preparation_identity"],
                    ) is None:
                raise ReceiptError("prepared integration firmware receipt is invalid")
    elif kind == "production":
        prepared_fields = INTEGRATION_PREPARED_FIRMWARE & receipt.keys()
        required = RECEIPT_REQUIRED[kind]
        if prepared_fields:
            required = required | INTEGRATION_PREPARED_FIRMWARE
        _validate_keys(receipt, required, required | RECEIPT_OPTIONAL)
        if prepared_fields and (
            prepared_fields != INTEGRATION_PREPARED_FIRMWARE
            or receipt["firmware_owner"] != "prepared-resource"
            or not isinstance(receipt["firmware_identity"], str)
            or PREPARED_FIRMWARE_IDENTITY.fullmatch(receipt["firmware_identity"]) is None
            or any(
                not isinstance(receipt[key], str)
                or re.fullmatch(r"[0-9a-f]{64}", receipt[key]) is None
                for key in ("firmware_preparation_identity", "qemu_argv_identity")
            )
        ):
            raise ReceiptError("prepared production firmware receipt is invalid")
    else:
        _validate_keys(receipt, RECEIPT_REQUIRED[kind],
                       RECEIPT_REQUIRED[kind] | RECEIPT_OPTIONAL)
    if receipt["schema"] != "scaffold.runner.v1":
        raise ReceiptError("unsupported runner receipt schema")
    if run_spec_identity and receipt["run_spec_identity"] != run_spec_identity:
        raise ReceiptError("runner RunSpec identity mismatch")
    if artifact_set_identity and receipt["artifact_set_identity"] != artifact_set_identity:
        raise ReceiptError("runner ArtifactSet identity mismatch")
    diagnostic_intent = _validate_attempt_journal(receipt_dir, receipt)
    qmp_outcome = _validate_qmp_journal(
        receipt_dir, receipt, diagnostic_intent=diagnostic_intent)
    _validate_live_capture_receipt(receipt, qmp_outcome)
    _validate_gdb_batch_receipt(receipt_dir, receipt)
    if kind == "integration":
        active_manifest = receipt_dir / "active-manifest.mf"
        active_payload = receipt_dir / "active-payload.bin"
        if not active_manifest.is_file() \
                or sha256_file(active_manifest) != receipt["manifest_sha256"]:
            raise ReceiptError("retained active manifest identity mismatch")
        if not active_payload.is_file() \
                or sha256_file(active_payload) != receipt["payload_sha256"]:
            raise ReceiptError("retained active payload identity mismatch")
        try:
            parsed_manifest = integration_manifest.parse(
                active_manifest.read_bytes(), active_payload.read_bytes())
        except (OSError, ValueError) as error:
            raise ReceiptError(f"retained active manifest is invalid: {error}") from error
        iterations, seed, injections, profile, terminal_policy, payload_id, \
            payload_size, payload_digest = parsed_manifest
        expected_manifest = {
            "iterations": str(iterations), "seed": str(seed),
            "inject": list(injections), "profile": profile,
            "terminal_policy": terminal_policy, "payload_id": payload_id,
            "payload_size": str(payload_size), "payload_sha256": payload_digest,
            "manifest_source_sha256": receipt["manifest_sha256"],
            "payload_source_sha256": payload_digest,
        }
        if any(receipt.get(key) != value for key, value in expected_manifest.items()):
            raise ReceiptError("runner receipt contradicts retained active manifest")
    terminal = read_receipt(receipt_dir / "runner-terminal.txt")
    _validate_keys(terminal, {"runner_exit_status"}, TERMINAL_ALLOWED)
    if kind == "production":
        expected_outcome = receipt["expected_outcome"]
        if expected_outcome not in PRODUCTION_TERMINAL_REASONS:
            raise ReceiptError("unsupported production expected outcome")
        if terminal["runner_exit_status"] == "0" and (
            terminal.get("exit_reason") != PRODUCTION_TERMINAL_REASONS[expected_outcome]
            or "qemu_status" not in terminal
        ):
            raise ReceiptError("production terminal contradicts expected outcome")
    if TERMINAL_TRANSPORT & terminal.keys():
        _validate_keys(terminal,
            {"qemu_status", "exit_reason", "runner_exit_status"} | TERMINAL_TRANSPORT,
            TERMINAL_ALLOWED)
        expected = {
            "qemu_status": "9",
            "exit_reason": "uart-failure-bounded",
            "runner_exit_status": "0",
            "transport_schema": "scaffold.uart-transport.v1",
            "transport": "uart16550-com1",
            "transport_fault": "permanent-busy",
            "transport_outcome": "poll-budget-exhausted",
            "transport_source": "guest-latch-debug-exit",
            "terminal_envelope": "not-complete",
            "watchdog": "not-fired",
            "diagnostic_verdict": "no-pass",
        }
        if kind != "integration" or receipt.get("inject") != ["fatal-uart-busy"] \
                or any(terminal.get(key) != value for key, value in expected.items()):
            raise ReceiptError("UART transport receipt contradicts runner evidence")
    diagnostic = _diagnostic_intent_summary(
        receipt_dir, diagnostic_intent, qmp_outcome)
    return {"receipt": receipt, "terminal": terminal,
            "diagnostic_intent": diagnostic}


def _validate_qmp_journal(
    receipt_dir: Path,
    receipt: dict[str, object],
    *,
    diagnostic_intent: dict[str, object] | None,
) -> dict[str, object]:
    journal = receipt_dir / "qmp.jsonl"
    fields_present = QMP_RECEIPT_FIELDS & receipt.keys()
    if not fields_present and not journal.is_file():
        return {"diagnostic_outcome": None, "commands": {}, "events": []}
    if fields_present != QMP_RECEIPT_FIELDS or not journal.is_file():
        raise ReceiptError("QMP journal binding is incomplete")
    if receipt["qmp_journal_schema"] != QMP_JOURNAL_SCHEMA \
            or sha256_file(journal) != receipt["qmp_journal_sha256"]:
        raise ReceiptError("QMP journal identity mismatch")
    attempts: dict[str, dict[str, object]] = {}
    allowed_records = {"connection", "greeting", "command", "response",
                       "event", "error", "disconnect"}
    allowed_outcomes = {"accepted", "rejected", "unknown", "unavailable"}
    diagnostic_outcome: str | None = None
    injection_count = 0
    command_evidence: dict[str, dict[str, object]] = {}
    events: list[str] = []
    try:
        lines = journal.read_text(encoding="ascii", errors="strict").splitlines()
        if not lines:
            raise ValueError("journal is empty")
        for line in lines:
            record = json.loads(line)
            if not isinstance(record, dict) or record.get("schema") != QMP_JOURNAL_SCHEMA:
                raise ValueError("record contract mismatch")
            record_type = record.get("record")
            attempt_id = record.get("attempt_id")
            if record_type not in allowed_records or not isinstance(attempt_id, str) \
                    or not attempt_id:
                raise ValueError("attempt identity mismatch")
            receipt_attempt = receipt.get("attempt_uuid")
            if receipt_attempt is not None and attempt_id != receipt_attempt:
                raise ValueError("attempt identity contradicts runner receipt")
            state = attempts.setdefault(attempt_id, {
                "sequence": 0, "connected": False, "greeted": False,
                "commands": {}, "terminal": set(), "failures": {}, "errors": 0,
            })
            expected_sequence = int(state["sequence"]) + 1
            if record.get("sequence") != expected_sequence:
                raise ValueError("record sequence mismatch")
            state["sequence"] = expected_sequence
            commands = state["commands"]
            terminal = state["terminal"]
            failures = state["failures"]
            assert isinstance(commands, dict) and isinstance(terminal, set) \
                and isinstance(failures, dict)
            if record_type == "connection":
                if state["connected"]:
                    raise ValueError("duplicate connection")
                state["connected"] = True
                state["greeted"] = False
            elif record_type == "greeting":
                if not state["connected"] or state["greeted"] \
                        or not isinstance(record.get("message"), dict):
                    raise ValueError("invalid greeting")
                state["greeted"] = True
            elif record_type == "command":
                command_id = record.get("id")
                command = record.get("command")
                request = record.get("request")
                if not state["greeted"] or not isinstance(command_id, str) \
                        or not command_id.startswith(f"{attempt_id}-qmp-") \
                        or not isinstance(command, str) or not command \
                        or not isinstance(request, dict) \
                        or request.get("id") != command_id \
                        or request.get("execute") != command or command_id in commands:
                    raise ValueError("invalid command")
                commands[command_id] = command
                command_evidence[command_id] = {"command": command}
                if command == "human-monitor-command":
                    raise ValueError("human-monitor-command is not admissible evidence")
                if command == "inject-nmi":
                    injection_count += 1
                    if diagnostic_intent is None \
                            or command_id != diagnostic_intent.get("qmp_command_id") \
                            or record.get("diagnostic_token") \
                            != diagnostic_intent.get("diagnostic_token") \
                            or record.get("serial") != diagnostic_intent.get("serial"):
                        raise ValueError("inject-nmi has no matching diagnostic intent")
            elif record_type == "response" and record.get("matched") is not False:
                command_id = record.get("id")
                outcome = record.get("outcome")
                message = record.get("message")
                if command_id not in commands or command_id in terminal \
                        or outcome not in allowed_outcomes \
                        or record.get("command") != commands.get(command_id):
                    raise ValueError("invalid response")
                if command_id in failures \
                        and failures[command_id] != outcome:
                    raise ValueError("response contradicts command failure")
                if outcome == "accepted":
                    if not isinstance(message, dict) or message.get("id") != command_id \
                            or "return" not in message or "error" in message:
                        raise ValueError("accepted response has no matching QMP return")
                elif outcome == "rejected":
                    if not isinstance(message, dict) or message.get("id") != command_id \
                            or "error" not in message or "return" in message:
                        raise ValueError("rejected response has no matching QMP error")
                elif command_id not in failures:
                    raise ValueError("unobserved response outcome has no command error")
                failures.pop(command_id, None)
                terminal.add(command_id)
                command_evidence[command_id].update(
                    outcome=outcome,
                    value=message.get("return") if isinstance(message, dict) else None,
                )
                if diagnostic_intent is not None \
                        and command_id == diagnostic_intent.get("qmp_command_id"):
                    diagnostic_outcome = str(outcome)
            elif record_type == "error" and ("id" in record or "command_id" in record):
                command_id = record.get("id", record.get("command_id"))
                outcome = record.get("outcome")
                if command_id not in commands or command_id in terminal \
                        or command_id in failures or outcome not in allowed_outcomes:
                    raise ValueError("invalid command error")
                failures[command_id] = outcome
                command_evidence[command_id]["outcome"] = outcome
                if diagnostic_intent is not None \
                        and command_id == diagnostic_intent.get("qmp_command_id"):
                    diagnostic_outcome = str(outcome)
            elif record_type == "error":
                state["errors"] = int(state["errors"]) + 1
            elif record_type == "event" and not isinstance(record.get("message"), dict):
                raise ValueError("invalid event")
            elif record_type == "event":
                message = record["message"]
                assert isinstance(message, dict)
                event = message.get("event")
                if isinstance(event, str):
                    events.append(event)
            elif record_type == "disconnect":
                if not state["connected"]:
                    raise ValueError("invalid disconnect")
                state["connected"] = False
                state["greeted"] = False
        for state in attempts.values():
            commands = state["commands"]
            terminal = state["terminal"]
            failures = state["failures"]
            assert isinstance(commands, dict) and isinstance(terminal, set) \
                and isinstance(failures, dict)
            if set(commands) != terminal | set(failures) \
                    or not commands and not state["errors"]:
                raise ValueError("incomplete command")
        if injection_count > 1:
            raise ValueError("multiple inject-nmi commands")
    except (OSError, UnicodeDecodeError, json.JSONDecodeError, ValueError) as error:
        raise ReceiptError(f"QMP journal is malformed: {error}") from error
    return {
        "diagnostic_outcome": diagnostic_outcome,
        "commands": command_evidence,
        "events": events,
    }


def _validate_live_capture_receipt(
    receipt: dict[str, object], qmp_evidence: dict[str, object],
) -> None:
    fields = {
        "host_capture", "qmp_stop_outcome", "qmp_stop_command_id",
        "qmp_stop_event", "qmp_status_outcome", "qmp_status_command_id",
        "qmp_status",
    }
    present = fields & receipt.keys()
    if not present:
        return
    if present != fields:
        raise ReceiptError("live capture receipt binding is incomplete")
    if receipt["host_capture"] not in {
            "post-event-quiescent", "partial", "unavailable"}:
        raise ReceiptError("live capture classification is invalid")
    if receipt["qmp_stop_event"] not in {"observed", "not-observed"}:
        raise ReceiptError("live capture STOP event state is invalid")
    commands = qmp_evidence["commands"]
    events = qmp_evidence["events"]
    assert isinstance(commands, dict) and isinstance(events, list)
    for prefix, command in (("qmp_stop", "stop"), ("qmp_status", "query-status")):
        command_id = receipt[f"{prefix}_command_id"]
        outcome = receipt[f"{prefix}_outcome"]
        if command_id == "unavailable":
            if outcome != "unavailable":
                raise ReceiptError("live capture unavailable command contradicts outcome")
            continue
        observed = commands.get(command_id)
        if not isinstance(observed, dict) or observed.get("command") != command \
                or observed.get("outcome") != outcome:
            raise ReceiptError("live capture command contradicts QMP journal")
    status_id = receipt["qmp_status_command_id"]
    observed_status = None
    if status_id != "unavailable":
        status_command = commands[status_id]
        assert isinstance(status_command, dict)
        value = status_command.get("value")
        if isinstance(value, dict):
            observed_status = value.get("status")
    expected_status = observed_status if isinstance(observed_status, str) else "unavailable"
    if receipt["qmp_status"] != expected_status \
            or receipt["qmp_stop_event"] != (
                "observed" if "STOP" in events else "not-observed"):
        raise ReceiptError("live capture state contradicts QMP journal")
    expected_capture = "post-event-quiescent" \
        if receipt["qmp_status_outcome"] == "accepted" \
        and receipt["qmp_status"] == "paused" else "partial"
    if receipt["qmp_stop_command_id"] == "unavailable" \
            and receipt["qmp_status_command_id"] == "unavailable":
        expected_capture = "unavailable"
    if receipt["host_capture"] != expected_capture:
        raise ReceiptError("live capture classification contradicts QMP state")


def _validate_gdb_batch_receipt(
    receipt_dir: Path, receipt: dict[str, object],
) -> None:
    fields = {
        "gdb_batch_status", "gdb_batch_reason", "gdb_batch_exit_status",
        "gdb_batch_threads", "gdb_batch_sha256",
    }
    present = fields & receipt.keys()
    if not present:
        return
    if present != fields:
        raise ReceiptError("GDB batch receipt binding is incomplete")
    status = receipt["gdb_batch_status"]
    if status not in {"complete", "partial", "unavailable"}:
        raise ReceiptError("GDB batch status is invalid")
    log = receipt_dir / "gdb-batch.log"
    digest = receipt["gdb_batch_sha256"]
    if status == "unavailable":
        if digest != "unavailable" or log.is_file() \
                or receipt.get("host_capture") == "post-event-quiescent" \
                and receipt["gdb_batch_reason"] == "not-attempted":
            raise ReceiptError("unavailable GDB batch receipt contradicts evidence")
        return
    if receipt.get("host_capture") != "post-event-quiescent" \
            or not log.is_file() or not isinstance(digest, str) \
            or not re.fullmatch(r"[0-9a-f]{64}", digest) \
            or sha256_file(log) != digest:
        raise ReceiptError("GDB batch evidence identity mismatch")
    threads = receipt["gdb_batch_threads"]
    if not isinstance(threads, str) or not threads.isdigit():
        raise ReceiptError("GDB batch thread count is invalid")
    expected_threads = receipt.get("qemu_smp")
    if status == "complete" and (
            receipt["gdb_batch_exit_status"] != "0"
            or not isinstance(expected_threads, str) or not expected_threads.isdigit()
            or int(threads) != int(expected_threads)):
        raise ReceiptError("complete GDB batch has no all-vCPU register evidence")


def _host_register_summary(
    receipt_dir: Path, receipt: dict[str, object],
) -> dict[str, object]:
    status = receipt.get("gdb_batch_status", "unavailable")
    log = receipt_dir / "gdb-batch.log"
    return {
        "status": status,
        "reason": receipt.get("gdb_batch_reason", "not-attempted"),
        "exit_status": receipt.get("gdb_batch_exit_status", "unavailable"),
        "threads": receipt.get("gdb_batch_threads", "unavailable"),
        "path": str(log) if log.is_file() else None,
        "sha256": receipt.get("gdb_batch_sha256") if log.is_file() else None,
        "consistency": "post-event-quiescent" if status in {"complete", "partial"}
        else "unavailable",
    }


def _validate_attempt_journal(
    receipt_dir: Path, receipt: dict[str, object],
) -> dict[str, object] | None:
    journal = receipt_dir / "attempt.jsonl"
    fields_present = ATTEMPT_RECEIPT_FIELDS & receipt.keys()
    if not fields_present and not journal.is_file():
        return None
    if fields_present != ATTEMPT_RECEIPT_FIELDS or not journal.is_file():
        raise ReceiptError("attempt journal binding is incomplete")
    if receipt["attempt_journal_schema"] != ATTEMPT_JOURNAL_SCHEMA \
            or sha256_file(journal) != receipt["attempt_journal_sha256"]:
        raise ReceiptError("attempt journal identity mismatch")
    allowed = {"attempt-created", "runner-prepared", "qemu-started",
               "qmp-socket-observed", "diagnostic-intent",
               "terminal-observed"}
    expected_uuid = receipt["attempt_uuid"]
    try:
        parsed_uuid = uuid.UUID(str(expected_uuid))
    except ValueError as error:
        raise ReceiptError(
            "attempt journal is malformed: attempt UUID is invalid") from error
    if str(parsed_uuid) != expected_uuid:
        raise ReceiptError(
            "attempt journal is malformed: attempt UUID is not canonical")
    records: list[dict[str, object]] = []
    try:
        for sequence, line in enumerate(
                journal.read_text(encoding="ascii", errors="strict").splitlines(), 1):
            record = json.loads(line)
            if not isinstance(record, dict) \
                    or record.get("schema") != ATTEMPT_JOURNAL_SCHEMA \
                    or record.get("attempt_uuid") != expected_uuid \
                    or record.get("sequence") != sequence \
                    or record.get("record") not in allowed:
                raise ValueError("record contract mismatch")
            records.append(record)
        if not records or records[0].get("record") != "attempt-created":
            raise ValueError("attempt-created must be first")
        if sum(record.get("record") == "attempt-created" for record in records) != 1 \
                or sum(record.get("record") == "runner-prepared" for record in records) != 1 \
                or sum(record.get("record") == "qemu-started" for record in records) != 1 \
                or sum(record.get("record") == "diagnostic-intent" for record in records) > 1 \
                or sum(record.get("record") == "terminal-observed" for record in records) != 1:
            raise ValueError("attempt lifecycle cardinality mismatch")
        kinds = [record.get("record") for record in records]
        prepared_index = kinds.index("runner-prepared")
        started_index = kinds.index("qemu-started")
        terminal_index = kinds.index("terminal-observed")
        socket_indexes = [index for index, kind in enumerate(kinds)
                          if kind == "qmp-socket-observed"]
        intent_indexes = [index for index, kind in enumerate(kinds)
                          if kind == "diagnostic-intent"]
        if not (prepared_index < started_index < terminal_index) \
                or terminal_index != len(records) - 1 \
                or any(not (started_index < index < terminal_index)
                       for index in socket_indexes) \
                or any(not (started_index < index < terminal_index)
                       or not any(socket_index < index for socket_index in socket_indexes)
                       for index in intent_indexes):
            raise ValueError("attempt lifecycle ordering mismatch")
        created = records[0]
        boot_nonce = created.get("boot_nonce")
        diagnostic_token = created.get("diagnostic_token")
        if not isinstance(boot_nonce, dict) \
                or boot_nonce.get("status") != "not-observed" \
                or not isinstance(diagnostic_token, dict) \
                or diagnostic_token.get("status") != "not-issued":
            raise ValueError("attempt diagnostic identity state is invalid")
        if created.get("build_identity") != receipt["build_identity"] \
                or created.get("artifact_set_identity") \
                != receipt["artifact_set_identity"] \
                or created.get("run_spec_identity") != receipt["run_spec_identity"]:
            raise ValueError("attempt build or artifact identity mismatch")
        prepared = next(record for record in records
                        if record.get("record") == "runner-prepared")
        prepared_socket = prepared.get("qmp_socket")
        prepared_executable = prepared.get("qemu_resolved_path")
        prepared_argv = prepared.get("qemu_argv_sha256")
        if prepared.get("qemu_path") != receipt["qemu_path"] \
                or not isinstance(prepared_socket, str) or not prepared_socket \
                or not isinstance(prepared_executable, str) or not prepared_executable \
                or not isinstance(prepared_argv, str) \
                or not re.fullmatch(r"[0-9a-f]{64}", prepared_argv):
            raise ValueError("attempt QEMU configuration mismatch")
        started = next(record for record in records
                       if record.get("record") == "qemu-started")
        process = started.get("qemu_process")
        if not isinstance(process, dict) or process.get("status") != "observed" \
                or not isinstance(process.get("pid"), int) or process["pid"] <= 0 \
                or not isinstance(process.get("proc_start_ticks"), int) \
                or process["proc_start_ticks"] < 0 \
                or not isinstance(process.get("executable_path"), str) \
                or not isinstance(process.get("executable_device"), int) \
                or not isinstance(process.get("executable_inode"), int) \
                or not isinstance(process.get("argv_sha256"), str) \
                or not re.fullmatch(r"[0-9a-f]{64}", process["argv_sha256"]) \
                or process.get("executable_path") != prepared_executable \
                or process.get("argv_sha256") != prepared_argv:
            raise ValueError("QEMU process start identity is invalid")
        try:
            if str(uuid.UUID(str(process.get("host_boot_id")))) \
                    != process.get("host_boot_id"):
                raise ValueError("host boot ID is not canonical")
        except ValueError as error:
            raise ValueError("QEMU host boot identity is invalid") from error
        offsets: list[int] = []
        stream_key: tuple[int, int] | None = None
        for record in records:
            serial = record.get("serial")
            if isinstance(serial, dict) and serial.get("status") == "observed":
                offset = serial.get("offset")
                device = serial.get("device")
                inode = serial.get("inode")
                if not isinstance(offset, int) or offset < 0 \
                        or not isinstance(device, int) or not isinstance(inode, int):
                    raise ValueError("serial offset is invalid")
                current_key = (device, inode)
                if stream_key is None:
                    stream_key = current_key
                elif current_key != stream_key:
                    raise ValueError("serial stream identity changed")
                offsets.append(offset)
        if offsets != sorted(offsets):
            raise ValueError("serial offsets regressed")
        retained_serial = receipt_dir / "serial.log"
        if retained_serial.is_file() and offsets \
                and offsets[-1] != retained_serial.stat().st_size:
            raise ValueError("terminal serial offset mismatch")
        terminal = next(record for record in records
                        if record.get("record") == "terminal-observed")
        terminal_serial = terminal.get("serial")
        if retained_serial.is_file():
            if not isinstance(terminal_serial, dict) \
                    or terminal_serial.get("status") != "observed" \
                    or stream_key is None \
                    or terminal_serial.get("device") != stream_key[0] \
                    or terminal_serial.get("inode") != stream_key[1] \
                    or terminal_serial.get("sha256") != sha256_file(retained_serial):
                raise ValueError("terminal serial identity mismatch")
        socket_records = [record for record in records
                          if record.get("record") == "qmp-socket-observed"]
        qmp_journal = receipt_dir / "qmp.jsonl"
        if qmp_journal.is_file():
            qmp_connections = [record for record in (
                json.loads(line) for line in qmp_journal.read_text(
                    encoding="ascii", errors="strict").splitlines())
                if record.get("record") == "connection"]
            if len(socket_records) != len(qmp_connections) or any(
                    observed.get("socket") != prepared_socket
                    or observed.get("socket") != connection.get("socket")
                    or observed.get("socket_device") != connection.get("socket_device")
                    or observed.get("socket_inode") != connection.get("socket_inode")
                    or observed.get("peer_pid") != process.get("pid")
                    or observed.get("peer_pid") != connection.get("peer_pid")
                    or observed.get("peer_uid") != connection.get("peer_uid")
                    or observed.get("peer_gid") != connection.get("peer_gid")
                    for observed, connection in zip(socket_records, qmp_connections)):
                raise ValueError("attempt QMP socket identity mismatch")
        elif socket_records:
            raise ValueError("attempt has QMP socket evidence without QMP journal")
        intents = [record for record in records
                   if record.get("record") == "diagnostic-intent"]
        intent = intents[0] if intents else None
        if intent is not None:
            token = intent.get("diagnostic_token")
            command_id = intent.get("qmp_command_id")
            serial = intent.get("serial")
            try:
                token_valid = str(uuid.UUID(str(token))) == token
            except ValueError:
                token_valid = False
            if intent.get("action") != "qmp-inject-nmi" or not token_valid \
                    or not isinstance(command_id, str) \
                    or not command_id.startswith(f"{expected_uuid}-qmp-") \
                    or not isinstance(serial, dict) \
                    or serial.get("status") != "observed" \
                    or not isinstance(terminal_serial, dict) \
                    or serial.get("path") != terminal_serial.get("path") \
                    or serial.get("device") != terminal_serial.get("device") \
                    or serial.get("inode") != terminal_serial.get("inode") \
                    or not isinstance(serial.get("offset"), int) \
                    or serial["offset"] > terminal_serial["offset"]:
                raise ValueError("diagnostic intent is invalid")
    except (OSError, UnicodeDecodeError, json.JSONDecodeError, ValueError) as error:
        raise ReceiptError(f"attempt journal is malformed: {error}") from error
    return intent


def _diagnostic_intent_summary(
    receipt_dir: Path,
    intent: dict[str, object] | None,
    qmp_evidence: dict[str, object],
) -> dict[str, object]:
    if intent is None:
        return {"status": "not-issued"}
    serial = intent["serial"]
    assert isinstance(serial, dict)
    intent_offset = int(serial["offset"])
    serial_path = receipt_dir / "serial.log"
    terminal_offset = None
    if serial_path.is_file():
        offset = serial_path.read_bytes().find(b"zero.dump.envelope.v1 begin")
        terminal_offset = offset if offset >= 0 else None
    ordering = "none" if terminal_offset is None else \
        "at-or-after-pre-command-observation" \
        if terminal_offset >= intent_offset else "before-pre-command-observation"
    return {
        "status": "issued",
        "diagnostic_verdict": "no-pass",
        "diagnostic_token": intent["diagnostic_token"],
        "qmp_command_id": intent["qmp_command_id"],
        "serial_offset": intent_offset,
        "qmp_outcome": qmp_evidence.get("diagnostic_outcome") or "unavailable",
        "terminal_begin_offset": terminal_offset,
        "ordering": ordering,
        "correlation": "qmp-associated"
        if qmp_evidence.get("diagnostic_outcome") == "accepted" \
        and ordering == "at-or-after-pre-command-observation"
        else "unproven",
    }


def read_receipt(path: Path) -> dict[str, object]:
    if not path.is_file():
        raise ReceiptError(f"receipt is missing: {path}")
    values: dict[str, object] = {}
    for line_number, line in enumerate(path.read_text(encoding="utf-8", errors="strict").splitlines(), 1):
        try:
            fields = parse_fields(line)
        except StructuredKVError as error:
            raise ReceiptError(f"malformed receipt line {line_number}: {error}") from error
        if len(fields) != 1:
            raise ReceiptError(f"receipt line {line_number} must contain one field")
        key, value = next(iter(fields.items()))
        if key in values:
            raise ReceiptError(f"duplicate receipt key: {key}")
        values[key] = value
    return values


def _validate_keys(values: dict[str, object], required: set[str], allowed: set[str]) -> None:
    missing = required - values.keys()
    unknown = values.keys() - allowed
    if missing:
        raise ReceiptError(f"missing receipt keys: {', '.join(sorted(missing))}")
    if unknown:
        raise ReceiptError(f"unknown receipt keys: {', '.join(sorted(unknown))}")


def _symbol_from_receipt(receipt: dict[str, object], fallback: Path | None) -> tuple[Path | None, str]:
    configured = receipt.get("symbol_path")
    path = Path(configured) if isinstance(configured, str) and configured else fallback
    if path is not None and not path.is_absolute():
        path = REPO_ROOT / path
    expected = receipt.get("symbol_sha256")
    if path is None or not path.is_file():
        return None, "unavailable"
    if isinstance(expected, str) and expected and sha256_file(path) != expected:
        return None, "stale"
    return path, "verified" if isinstance(expected, str) and expected else "unverified"


def _resolve_panic_callers(parsed: dict[str, object], symbol_file: Path | None, result_dir: Path) -> list[str]:
    callers = parsed["panic_callers"]
    if not callers or symbol_file is None or not symbol_file.is_file():
        return []
    try:
        resolved = resolve_panic_callers(symbol_file, callers)
    except (OSError, subprocess.TimeoutExpired) as error:
        resolved = [f"resolver unavailable: {error}"]
    (result_dir / "stacktrace.log").write_text("\n".join(resolved) + "\n", encoding="utf-8")
    return resolved
