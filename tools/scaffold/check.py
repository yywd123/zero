from __future__ import annotations

import argparse
from dataclasses import dataclass

import common

@dataclass(frozen=True)
class Check:
    id: str
    argv: tuple[str, ...]
    timeout: float = 120.0


TARGETS = (
    "check-abi-namespace",
    "check-device-v1-source-manifest",
    "check-active-device-integration-source",
    "check-active-wait-operation-source",
    "check-early-direct-map-source",
    "check-ap-fatal-entry-source",
    "check-interrupt-lifecycle-source",
    "check-integration-hook-boundary",
    "check-vtd-capability-source",
    "check-integration-vector-budget",
    "check-efi-relocator-source",
    "check-boot-env-boundary",
    "check-test-manifest-source",
    "check-production-profile-source",
    "check-device-boundaries",
    "check-integration-layout",
    "check-integration-catalog",
    "check-public-headers",
    "check-production-includes",
    "check-repository-layout",
    "check-compile-commands",
    "check-diff",
    "check-shell-syntax",
    "check-no-generated-source-artifacts",
    "check-scaffold",
)

REPOSITORY_CHECKS = tuple(Check(target[6:], ("make", target)) for target in TARGETS)

def register_cli_argparser(subcommands : argparse._SubParsersAction[argparse.ArgumentParser]) -> None:
    check_parser = subcommands.add_parser("check", help="check repository content")

def run(argument : argparse.Namespace) -> int:
    run_id = common.new_run_id("check")
    result_dir = common.make_result_dir("check", run_id)
    manifest: dict[str, object] = {
        "schema": "scaffold.check.v1",
        "run_id": run_id,
        "transaction": "check",
        "profile": "repository",
        "status": "RUNNING",
        "started_at": common.utc_now(),
        "repository": common.git_identity(),
        "checks": [],
    }
    common.write_json(result_dir / "manifest.json", manifest)
    results: list[dict[str, object]] = []
    interrupted = False
    total = len(REPOSITORY_CHECKS)
    for index, check in enumerate(REPOSITORY_CHECKS, 1):
        print(f"[{index:02d}/{total:02d}] {check.id} ...", flush=True)
        log_name = f"{index:02d}-{check.id}.log"
        try:
            command = common.run_command(check.argv, log_path=result_dir / log_name, execution_timeout=check.timeout)
        except KeyboardInterrupt:
            interrupted = True
            results.append(
                {
                    "id": check.id,
                    "status": "INTERRUPTED",
                    "argv": list(check.argv),
                    "timeout_seconds": check.timeout,
                    "log": log_name,
                    "rerun": common.shell_command(check.argv),
                }
            )
            break
        except OSError as error:
            results.append(
                {
                    "id": check.id,
                    "status": "ERROR",
                    "argv": list(check.argv),
                    "launch_error": str(error),
                    "timeout_seconds": check.timeout,
                    "log": log_name,
                    "rerun": common.shell_command(check.argv),
                }
            )
            print(f"[{index:02d}/{total:02d}] {check.id}: ERROR ({error})")
            continue
        status = "ERROR" if command.timed_out else ("PASS" if command.exit_code == 0 else "FAIL")
        result = {
            "id": check.id,
            "status": status,
            "argv": command.argv,
            "exit_code": command.exit_code,
            "duration_seconds": command.duration_seconds,
            "timeout_seconds": check.timeout,
            "log": log_name,
            "rerun": common.shell_command(check.argv),
        }
        results.append(result)
        print(f"[{index:02d}/{total:02d}] {check.id}: {status} ({command.duration_seconds:.3f}s)")
        manifest["checks"] = results
        common.write_json(result_dir / "manifest.json", manifest)

    failures = [result for result in results if result["status"] != "PASS"]
    status = "INTERRUPTED" if interrupted else ("FAIL" if failures else "PASS")
    manifest.update(
        status=status,
        finished_at=common.utc_now(),
        checks=results,
        summary={
            "total": total,
            "executed": len(results),
            "passed": len(results) - len(failures),
            "failed": len(failures),
        },
    )
    common.write_json(result_dir / "manifest.json", manifest)
    print(f"check repository: {status} passed={len(results) - len(failures)}/{total}")
    for result in failures:
        print(f"  {result['status']} {result['id']}: {result['rerun']}")
    common.print_result_path(result_dir)
    return 130 if interrupted else (1 if failures else 0)
