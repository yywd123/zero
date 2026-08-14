from __future__ import annotations

import subprocess
from pathlib import Path

from common import REPO_ROOT, sha256_file, utc_now, write_json
from dump_decode import DumpDecodeError, decode_dump, dump_json_value, format_dump
from serial import classify_debug_exit, parse_serial
from structured_kv import StructuredKVError, parse_fields


class ReceiptError(ValueError):
    pass


RECEIPT_REQUIRED = {
    "integration": {
        "schema", "kind", "run_spec_identity", "artifact_set_identity",
        "ovmf_path", "ovmf_sha256", "efi_path", "efi_sha256",
        "esp_efi_path", "esp_efi_sha256", "manifest_source_path", "manifest_source_sha256",
        "manifest_path", "manifest_sha256", "payload_id", "payload_size",
        "payload_source_path", "payload_source_sha256", "payload_path", "payload_sha256",
        "esp_image_path", "esp_image_sha256", "image_result_path", "image_spec_identity",
        "image_result_identity", "qemu_version", "qemu_accel", "qemu_cpu",
        "qemu_smp", "timeout_seconds", "profile", "terminal_policy", "seed", "iterations", "inject",
    },
    "production": {
        "schema", "kind", "run_spec_identity", "artifact_set_identity",
        "profile", "oracle", "ovmf_path", "ovmf_sha256", "efi_path", "efi_sha256",
        "private_esp_efi", "private_esp_sha256", "qemu_version", "qemu_accel", "qemu_cpu",
        "qemu_smp", "timeout_seconds",
    },
}
RECEIPT_OPTIONAL = {"symbol_path", "symbol_sha256", "gdb_attach", "gdb_attach_reason"}
TERMINAL_ALLOWED = {"qemu_status", "exit_reason", "runner_exit_status"}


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
    serial_path = evidence_dir / "serial.log"
    parsed = parse_serial(serial_path)
    dump = None
    semantic_input = {"kind": "serial", "schema": "scaffold.serial.v1"}
    if serial_path.is_file():
        try:
            parsed_dump = decode_dump(serial_path.read_bytes())
            dump = dump_json_value(parsed_dump)
        except (OSError, DumpDecodeError):
            pass
        else:
            semantic_input = {
                "kind": "fatal_dump",
                "schema": "zero.dump.v1",
                "source": "serial",
            }
            write_json(result_dir / "dump.json", dump)
            (result_dir / "dump.txt").write_text(
                format_dump(parsed_dump), encoding="utf-8",
            )
    runner_timed_out = (evidence_dir / "host-timeout").is_file()
    receipt_source = receipt_dir or evidence_dir
    runner = read_runner_receipt(
        receipt_source,
        run_spec_identity=run_spec_identity,
        artifact_set_identity=artifact_set_identity,
    )
    receipt = runner["receipt"]
    terminal = runner["terminal"]
    qemu_status = terminal.get("qemu_status")
    debug_exit = (
        classify_debug_exit(int(qemu_status))
        if receipt.get("kind") == "integration" and qemu_status and qemu_status.isdigit()
        else None
    )
    bulk_preserved = (evidence_dir / "preservation-complete").is_file()
    capture = "partial" if bulk_preserved else "unavailable"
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
        "semantic_input": semantic_input,
        "dump": dump,
        "parsed": parsed,
        "panic_symbols": symbols,
        "symbol_state": symbol_state,
        "host_registers": {"status": "unavailable", "reason": "migration wrapper owns QEMU and exits before Scaffold capture"},
        "rerun": "see manifest command",
    }
    write_json(result_dir / "capture.json", summary)
    if (evidence_dir / "preservation-complete").is_file():
        write_json(evidence_dir / "capture.json", summary)
    return summary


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
    _validate_keys(receipt, RECEIPT_REQUIRED[kind], RECEIPT_REQUIRED[kind] | RECEIPT_OPTIONAL)
    if receipt["schema"] != "scaffold.runner.v1":
        raise ReceiptError("unsupported runner receipt schema")
    if run_spec_identity and receipt["run_spec_identity"] != run_spec_identity:
        raise ReceiptError("runner RunSpec identity mismatch")
    if artifact_set_identity and receipt["artifact_set_identity"] != artifact_set_identity:
        raise ReceiptError("runner ArtifactSet identity mismatch")
    terminal = read_receipt(receipt_dir / "runner-terminal.txt")
    _validate_keys(terminal, {"runner_exit_status"}, TERMINAL_ALLOWED)
    return {"receipt": receipt, "terminal": terminal}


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
    lines = [f"[<{caller['address']}>] +0x{caller['offset']}" for caller in callers]
    try:
        result = subprocess.run(
            ["python3", str(REPO_ROOT / "scripts" / "resolve_stacktrace.py"), str(symbol_file)],
            input="\n".join(lines) + "\n",
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=5,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        resolved = [f"resolver unavailable: {error}"]
    else:
        resolved = result.stdout.splitlines()
    (result_dir / "stacktrace.log").write_text("\n".join(resolved) + "\n", encoding="utf-8")
    return resolved
