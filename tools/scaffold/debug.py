from __future__ import annotations

import os
import shutil
from pathlib import Path

from capture import capture_evidence
from common import REPO_ROOT, git_identity, make_result_dir, new_run_id, print_result_path, run_logged, shell_command, utc_now, write_json


PROFILES = {
    "qemu-integration": ("make", "run-qemu-integration"),
    "production-efi-ready-smoke": ("make", "run-production-efi-ready-smoke"),
}

DEBUG_ENV_KEYS = (
    "BUILD_MODE", "CC", "OVMF_PATH", "PRODUCTION_INIT_PROFILE",
    "ZERO_QEMU_ACCEL", "ZERO_QEMU_CPU", "ZERO_QEMU_SMP", "ZERO_QEMU_TIMEOUT",
    "ZERO_TEST_SEED", "ZERO_TEST_ITERATIONS", "ZERO_TEST_INJECT_MASK",
    "ZERO_PRODUCTION_ADAPTER_REGRESSION", "ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY",
)


def run(profile: str, handler: str | None = None) -> int:
    if handler is not None:
        print("debug: --handler is reserved until the baseline API is implemented", flush=True)
        return 2
    run_id = new_run_id("debug")
    result_dir = make_result_dir("debug", run_id)
    evidence_dir = REPO_ROOT / "output" / "scaffold-runs" / run_id
    log_path = result_dir / "debug.log"
    command = list(PROFILES[profile])
    private_esp = result_dir / "esp"
    if profile == "qemu-integration":
        command.insert(1, f"ESP_DIR={private_esp.relative_to(REPO_ROOT)}")
    environment = os.environ.copy()
    environment["ZERO_QEMU_PRESERVE_DIR"] = str(evidence_dir)
    receipt_dir = result_dir / "runner-receipt"
    environment["ZERO_QEMU_RECEIPT_DIR"] = str(receipt_dir)
    debug_inputs = {key: environment[key] for key in DEBUG_ENV_KEYS if key in environment}
    rerun_argv = ["./scaffold", "debug", profile]
    if debug_inputs:
        rerun_argv = ["env", *(f"{key}={value}" for key, value in debug_inputs.items()), *rerun_argv]
    manifest: dict[str, object] = {
        "schema": "scaffold.debug.v1",
        "run_id": run_id,
        "transaction": "debug",
        "profile": profile,
        "status": "RUNNING",
        "started_at": utc_now(),
        "repository": git_identity(),
        "command": command,
        "log": str(log_path.relative_to(REPO_ROOT)),
        "evidence_directory": str(evidence_dir.relative_to(REPO_ROOT)),
        "handler": None,
        "private_esp": str(private_esp.relative_to(REPO_ROOT))
        if profile == "qemu-integration" else None,
        "inputs": debug_inputs,
        "rerun": shell_command(rerun_argv),
    }
    write_json(result_dir / "manifest.json", manifest)
    print(f"debug {profile}: starting", flush=True)
    try:
        command_result = run_logged(
            command, log_path, timeout=1800, env=environment, termination_grace=15,
        )
    except KeyboardInterrupt:
        capture = _finalize_evidence(evidence_dir, result_dir, run_id, profile, 130, receipt_dir=receipt_dir)
        manifest.update(
            status="INTERRUPTED",
            finished_at=utc_now(),
            initial_signal="host-signal",
            evidence_preserved=capture is not None,
            capture=capture,
        )
        write_json(result_dir / "manifest.json", manifest)
        print("debug: interrupted; preservation result recorded")
        print_result_path(result_dir)
        return 130
    except OSError as error:
        manifest.update(status="ERROR", finished_at=utc_now(), launch_error=str(error))
        write_json(result_dir / "manifest.json", manifest)
        print(f"debug: could not launch {command[0]}: {error}")
        print_result_path(result_dir)
        return 1

    try:
        capture = _finalize_evidence(
            evidence_dir, result_dir, run_id, profile, command_result.exit_code,
            command_result.timed_out, receipt_dir=receipt_dir,
        )
    except Exception as error:
        manifest.update(
            status="ERROR",
            finished_at=utc_now(),
            exit_code=command_result.exit_code,
            duration_seconds=command_result.duration_seconds,
            analysis_error=f"{type(error).__name__}: {error}",
            evidence_preserved=(evidence_dir / "preservation-complete").is_file(),
        )
        write_json(result_dir / "manifest.json", manifest)
        print(f"debug: evidence analysis failed: {error}")
        print_result_path(result_dir)
        return 1
    preserved = (evidence_dir / "preservation-complete").is_file()
    runner_timed_out = bool(capture and capture["runner_timed_out"])
    identity_error = command_result.exit_code == 0 and capture is None
    status = (
        "ERROR" if identity_error
        else "PASS" if command_result.exit_code == 0
        else "TIMEOUT" if command_result.timed_out or runner_timed_out
        else "FAIL"
    )
    manifest.update(
        status=status,
        finished_at=utc_now(),
        exit_code=command_result.exit_code,
        duration_seconds=command_result.duration_seconds,
        supervisor_timed_out=command_result.timed_out,
        runner_timed_out=runner_timed_out,
        evidence_preserved=preserved,
        receipt_preserved=capture is not None,
        identity_error="runner receipt unavailable" if identity_error else None,
        capture=capture,
        initial_signal=(
            "timeout" if status == "TIMEOUT"
            else "protocol-error" if status == "ERROR"
            else None if status == "PASS"
            else "runner-failure"
        ),
    )
    write_json(result_dir / "manifest.json", manifest)
    if not preserved and private_esp.is_dir():
        shutil.rmtree(private_esp)
    print(f"debug {profile}: {status}")
    if preserved:
        print(f"evidence: {evidence_dir.relative_to(REPO_ROOT)}")
    elif status == "PASS":
        print("evidence: successful temporary run cleaned by retention policy")
    else:
        print("evidence: unavailable (runner failed before creating a run directory)")
    print_result_path(result_dir)
    return 0 if status == "PASS" else 1


def _finalize_evidence(
    evidence_dir: Path,
    result_dir: Path,
    run_id: str,
    profile: str,
    exit_code: int,
    timed_out: bool = False,
    receipt_dir: Path | None = None,
) -> dict[str, object] | None:
    preserved = (evidence_dir / "preservation-complete").is_file()
    receipt_source = evidence_dir if preserved else receipt_dir
    if receipt_source is None:
        return None
    if receipt_source == receipt_dir and not (receipt_source / "receipt-complete").is_file():
        return None
    if not (receipt_source / "runner-receipt.txt").is_file():
        return None
    if preserved:
        evidence_manifest = {
            "schema": "scaffold.evidence.v1",
            "run_id": run_id,
            "profile": profile,
            "capture": "partial",
            "saved_at": utc_now(),
            "source_directory": str(evidence_dir.relative_to(REPO_ROOT)),
        }
        write_json(evidence_dir / "scaffold-evidence.json", evidence_manifest)
    return capture_evidence(
        evidence_dir,
        result_dir,
        exit_code=exit_code,
        timed_out=timed_out,
        run_id=run_id,
        profile=profile,
        symbol_file=None,
        receipt_dir=receipt_source,
    )
