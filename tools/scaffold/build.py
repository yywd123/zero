from __future__ import annotations

import os
from pathlib import Path

from common import (
    REPO_ROOT,
    command_identity,
    file_identity,
    git_identity,
    make_result_dir,
    new_run_id,
    print_result_path,
    run_logged,
    utc_now,
    write_json,
)


def run_production_generic(mode: str, cc: str) -> int:
    run_id = new_run_id("build")
    result_dir = make_result_dir("build", run_id)
    log_path = result_dir / "build.log"
    started_at = utc_now()
    cc_identity = command_identity([cc, "--version"])
    toolchain = "clang" if "clang" in cc_identity.lower() else "gcc"
    make_variables = {
        "ARCH": "x86_64",
        "BUILD_MODE": mode,
        "BUILD_PLATFORM": "linux",
        "CC": cc,
        "PRODUCTION_INIT_PROFILE": "generic",
        "QEMU_INTEGRATION_TEST": "0",
        "ZERO_DEVICE_V1_REGRESSION": "0",
    }
    argv = ["make", *(f"{key}={value}" for key, value in make_variables.items()), "all"]
    manifest: dict[str, object] = {
        "schema": "scaffold.build.v1",
        "run_id": run_id,
        "transaction": "build",
        "profile": "production-generic",
        "status": "RUNNING",
        "started_at": started_at,
        "repository": git_identity(),
        "command": argv,
        "make_variables": make_variables,
        "toolchain": {
            "cc": cc,
            "cc_identity": cc_identity,
            "ld_identity": command_identity([os.environ.get("LD", "ld"), "--version"]),
        },
        "log": "build.log",
        "timeout_seconds": 1800,
        "environment": {
            key: os.environ[key]
            for key in ("PATH", "SOURCE_DATE_EPOCH", "OVMF_PATH")
            if key in os.environ
        },
    }
    write_json(result_dir / "manifest.json", manifest)
    print(f"build production-generic: mode={mode} compiler={toolchain}", flush=True)
    try:
        command = run_logged(argv, log_path, timeout=1800)
    except KeyboardInterrupt:
        manifest.update(status="INTERRUPTED", finished_at=utc_now())
        write_json(result_dir / "manifest.json", manifest)
        print_result_path(result_dir)
        return 130
    except OSError as error:
        manifest.update(status="ERROR", finished_at=utc_now(), launch_error=str(error))
        write_json(result_dir / "manifest.json", manifest)
        print(f"build: could not launch {argv[0]}: {error}")
        print_result_path(result_dir)
        return 1

    obj_dir = REPO_ROOT / "output" / "obj" / mode / f"x86_64-{toolchain}-production-generic"
    artifact_paths = [
        obj_dir / "libzero.so",
        obj_dir / "zero.efi",
        obj_dir / "src/arch/x86_64/bin/production_init.bin",
    ]
    missing = [str(path.relative_to(REPO_ROOT)) for path in artifact_paths if not path.is_file()]
    artifacts = [file_identity(path) for path in artifact_paths if path.is_file()]
    status = "PASS" if command.exit_code == 0 and not missing else "FAIL"
    manifest.update(
        status=status,
        finished_at=utc_now(),
        exit_code=command.exit_code,
        duration_seconds=command.duration_seconds,
        artifacts=artifacts if status == "PASS" else [],
        stale_artifacts=artifacts if status != "PASS" else [],
        missing_artifacts=missing,
        timed_out=command.timed_out,
    )
    write_json(result_dir / "manifest.json", manifest)
    print(f"build production-generic: {status} artifacts={len(artifacts)}")
    if missing:
        print(f"missing artifacts: {', '.join(missing)}")
    print_result_path(result_dir)
    return 0 if status == "PASS" else 1
