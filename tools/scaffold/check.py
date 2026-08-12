from __future__ import annotations

import argparse
from dataclasses import asdict

import common
import config
from checkers import CheckContext, run as run_checker


def register_cli_argparser(subcommands: argparse._SubParsersAction[argparse.ArgumentParser]) -> None:
    check_parser = subcommands.add_parser("check", help="check repository content")
    check_parser.add_argument("profile", nargs="?", default="repository")
    check_parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def run(argument: argparse.Namespace) -> int:
    profile_name = getattr(argument, "profile", "repository")
    try:
        profile = config.check_profile(profile_name)
    except config.ConfigError as error:
        print(f"check: {error}")
        return 1

    check_ids = profile["checks"]
    assert isinstance(check_ids, list)
    run_id = common.new_run_id("check")
    result_dir = common.make_result_dir("check", run_id)
    context = CheckContext(common.REPO_ROOT, float(profile["timeout_seconds"]))
    results: list[dict[str, object]] = []
    interrupted = False
    total = len(check_ids)
    for index, checker_id in enumerate(check_ids, 1):
        assert isinstance(checker_id, str)
        print(f"[{index:02d}/{total:02d}] {checker_id} ...", flush=True)
        try:
            result = run_checker(checker_id, context)
        except KeyboardInterrupt:
            interrupted = True
            results.append({
                "condition_id": checker_id,
                "status": "INTERRUPTED",
                "source": "checker-registry",
                "observed": {},
                "failure_reason": "host signal",
            })
            break
        except Exception as error:
            result = {
                "checker": checker_id,
                "status": "ERROR",
                "observed": {},
                "failure_reason": f"{type(error).__name__}: {error}",
            }
        else:
            result = asdict(result)
            result["condition_id"] = result.pop("checker")
            result["source"] = "checker-registry"
        results.append(result)
        status = str(result["status"])
        print(f"[{index:02d}/{total:02d}] {checker_id}: {status}", flush=True)

    failures = [item for item in results if item["status"] not in ("PASS", "SKIP")]
    status = "INTERRUPTED" if interrupted else "FAIL" if failures else "PASS"
    manifest = {
        "schema": "scaffold.check-result.v2",
        "run_id": run_id,
        "transaction": "check",
        "profile": profile_name,
        "profile_identity": config.profile_identity("check", profile_name),
        "status": status,
        "started_at": common.utc_now(),
        "repository": common.git_identity(),
        "conditions": results,
        "summary": {
            "total": total,
            "executed": len(results),
            "passed": sum(item["status"] in ("PASS", "SKIP") for item in results),
            "failed": len(failures),
        },
        "finished_at": common.utc_now(),
    }
    common.write_json(result_dir / "result.json", manifest)
    print(f"check {profile_name}: {status} passed={manifest['summary']['passed']}/{total}")
    common.print_result_path(result_dir)
    return 130 if interrupted else 1 if failures else 0
