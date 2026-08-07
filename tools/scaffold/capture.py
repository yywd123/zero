from __future__ import annotations

import subprocess
from pathlib import Path

from common import REPO_ROOT, sha256_file, utc_now, write_json
from serial import classify_debug_exit, parse_serial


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
) -> dict[str, object]:
    serial_path = evidence_dir / "serial.log"
    parsed = parse_serial(serial_path)
    runner_timed_out = (evidence_dir / "host-timeout").is_file()
    receipt_source = receipt_dir or evidence_dir
    receipt = _read_receipt(receipt_source / "runner-receipt.txt")
    terminal = _read_receipt(receipt_source / "runner-terminal.txt")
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
        "schema": "scaffold.capture.v1",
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


def _read_receipt(path: Path) -> dict[str, str]:
    if not path.is_file():
        return {}
    values: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        key, separator, value = line.partition("=")
        if separator and key:
            values[key] = value
    return values


def _symbol_from_receipt(receipt: dict[str, str], fallback: Path | None) -> tuple[Path | None, str]:
    configured = receipt.get("symbol_path")
    path = Path(configured) if configured else fallback
    if path is not None and not path.is_absolute():
        path = REPO_ROOT / path
    expected = receipt.get("symbol_sha256")
    if path is None or not path.is_file():
        return None, "unavailable"
    if expected and sha256_file(path) != expected:
        return None, "stale"
    return path, "verified" if expected else "unverified"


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
