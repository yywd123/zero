from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import tempfile
import uuid
from pathlib import Path

import build
from capture import ReceiptError, read_runner_receipt
import common
import config


def _has_symlink_component(path: Path) -> bool:
    relative = path.relative_to(common.REPO_ROOT)
    return any(common.REPO_ROOT.joinpath(*relative.parts[:depth]).is_symlink()
               for depth in range(1, len(relative.parts) + 1))


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("release", help="run a release acceptance profile")
    parser.add_argument("profile", nargs="?", default="milestone")
    parser.add_argument("--only", action="append", default=[], metavar="STEP")
    parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def run(arguments: argparse.Namespace) -> int:
    try:
        profile = config.release_profile(arguments.profile)
    except config.ConfigError as error:
        print(f"release: {error}")
        return 1
    steps = profile["steps"]
    assert isinstance(steps, list)
    selected = set(arguments.only)
    known = {str(step["id"]) for step in steps if isinstance(step, dict)}
    unknown = selected - known
    if unknown:
        print("release: unknown steps:")
        for step_id in sorted(unknown):
            print(f"  {step_id}")
        print("release: available steps:")
        for step_id in sorted(known):
            print(f"  {step_id}")
        return 1
    partial = bool(selected)
    if selected:
        steps = [step for step in steps if isinstance(step, dict) and step["id"] in selected]
    if profile["require_clean"] and not partial and not _clean_tree():
        print("release: full release requires a clean Git worktree")
        return 1

    run_id = common.new_run_id("release")
    result_dir = common.make_result_dir("release", run_id)
    start_repository = common.git_identity()
    manifest: dict[str, object] = {
        "schema": "scaffold.release-result.v1",
        "run_id": run_id,
        "transaction": "release",
        "profile": arguments.profile,
        "profile_identity": config.profile_identity("release", arguments.profile),
        "status": "RUNNING",
        "partial": partial,
        "started_at": common.utc_now(),
        "repository": start_repository,
        "excluded": profile["excluded"],
        "steps": [],
    }
    common.write_json(result_dir / "manifest.json", manifest)
    results: list[dict[str, object]] = []
    release_artifact_set: dict[str, object] | None = None
    for index, step in enumerate(steps, 1):
        assert isinstance(step, dict)
        step_id = str(step["id"])
        argv = _step_argv(step, arguments.output)
        production: dict[str, object] | None = None
        production_receipt: dict[str, dict[str, str]] | None = None
        debug_receipt: dict[str, object] | None = None
        print(f"release [{index:02d}/{len(steps):02d}] {step_id} ...", flush=True)
        try:
            if step["kind"] == "production-artifacts":
                command, production = _production_artifact_set(
                    profile,
                    str(step["target_profile"]),
                    argv,
                    result_dir / f"{index:02d}-{step_id}.log",
                    arguments.output,
                    float(step["timeout_seconds"]),
                )
            elif step["kind"] == "production-smoke":
                if release_artifact_set is None:
                    raise ValueError("production smoke requires a preceding ProductionArtifactSet")
                argv = _production_smoke_argv(
                    str(step["target_profile"]), release_artifact_set,
                    str(profile["qemu_path"]))
                receipt_dir = result_dir / f"{index:02d}-{step_id}-runner-receipt"
                environment = common.controlled_environment()
                environment.update({
                    "SCAFFOLD_ARTIFACT_SET_IDENTITY": str(release_artifact_set["identity"]),
                    "SCAFFOLD_BUILD_IDENTITY": str(release_artifact_set["build_identity"]),
                    "SCAFFOLD_RUN_SPEC_IDENTITY": config.profile_identity("release", arguments.profile),
                    "SCAFFOLD_ATTEMPT_UUID": str(uuid.uuid4()),
                    "ZERO_SYMBOL_PATH": _artifact_path(release_artifact_set, "symbols"),
                    "ZERO_QEMU_RECEIPT_DIR": str(receipt_dir),
                })
                command = common.run_command(
                    argv,
                    env=environment,
                    log_path=result_dir / f"{index:02d}-{step_id}.log",
                    execution_timeout=float(step["timeout_seconds"]),
                    output_mode=arguments.output,
                    termination_timeout=15,
                )
                if command.exit_code == 0 and not command.timed_out:
                    production_receipt = _validate_production_receipt(
                        receipt_dir,
                        str(step["target_profile"]),
                        release_artifact_set,
                        config.profile_identity("release", arguments.profile),
                    )
            else:
                command = common.run_command(
                    argv,
                    log_path=result_dir / f"{index:02d}-{step_id}.log",
                    execution_timeout=float(step["timeout_seconds"]),
                    output_mode=arguments.output,
                    termination_timeout=15,
                )
                if command.exit_code == 0 and not command.timed_out \
                        and _is_uart_busy_debug_step(step):
                    debug_receipt = _debug_receipt(
                        result_dir / f"{index:02d}-{step_id}.log")
        except KeyboardInterrupt:
            manifest.update(status="INTERRUPTED", finished_at=common.utc_now(), steps=results)
            common.write_json(result_dir / "manifest.json", manifest)
            common.print_result_path(result_dir)
            return 130
        except (OSError, ValueError, ReceiptError) as error:
            results.append({"id": step_id, "kind": step["kind"], "status": "ERROR", "error": str(error), "argv": argv})
            break
        status = "PASS" if command.exit_code == 0 and not command.timed_out else "FAIL"
        step_result = {
            "id": step_id,
            "kind": step["kind"],
            "status": status,
            "exit_code": command.exit_code,
            "timed_out": command.timed_out,
            "duration_seconds": command.duration_seconds,
            "argv": argv,
            "log": f"{index:02d}-{step_id}.log",
        }
        if production is not None:
            step_result["production_artifact_set"] = production
            release_artifact_set = production
        if step["kind"] == "production-smoke" and release_artifact_set is not None:
            step_result["production_artifact_set_identity"] = release_artifact_set["identity"]
            step_result["efi_sha256"] = _artifact(release_artifact_set, "efi")["sha256"]
            if production_receipt is not None:
                step_result["runner_receipt"] = production_receipt
        if debug_receipt is not None:
            step_result["debug_receipt"] = debug_receipt
        results.append(step_result)
        print(f"release [{index:02d}/{len(steps):02d}] {step_id}: {status}")
        if status != "PASS":
            break
    passed = len(results) == len(steps) and all(result["status"] == "PASS" for result in results)
    end_repository = common.git_identity()
    repository_stable = start_repository["content_identity"] == end_repository["content_identity"]
    if not repository_stable:
        passed = False
    status = ("PARTIAL_PASS" if partial else "PASS") if passed else "FAIL"
    manifest.update(
        status=status,
        finished_at=common.utc_now(),
        repository_stable=repository_stable,
        steps=results,
    )
    if passed and not partial:
        try:
            receipt = _write_milestone_receipt(result_dir, manifest)
            manifest["milestone_receipt"] = str(receipt.relative_to(common.REPO_ROOT))
        except (OSError, ValueError) as error:
            passed = False
            status = "FAIL"
            manifest.update(status=status, receipt_error=str(error))
    common.write_json(result_dir / "manifest.json", manifest)
    print(f"release {arguments.profile}: {status} passed={sum(result['status'] == 'PASS' for result in results)}/{len(steps)}")
    common.print_result_path(result_dir)
    return 0 if passed else 1


def _debug_receipt(log_path: Path) -> dict[str, object]:
    result_lines = [line.removeprefix("result: ")
                    for line in log_path.read_text(encoding="utf-8").splitlines()
                    if line.startswith("result: ")]
    if len(result_lines) != 1:
        raise ReceiptError("debug step did not publish exactly one result path")
    result_path = common.REPO_ROOT / result_lines[0]
    try:
        manifest = json.loads((result_path / "manifest.json").read_text(encoding="utf-8"))
        capture = manifest["capture"]
        return {
            "result": result_lines[0],
            "runner_receipt": capture["runner_receipt"],
            "runner_terminal": capture["runner_terminal"],
            "serial": capture["serial"],
            "active_manifest": capture["active_manifest"],
            "active_payload": capture["active_payload"],
        }
    except (KeyError, OSError, TypeError, json.JSONDecodeError) as error:
        raise ReceiptError(f"debug step receipt is malformed: {error}") from error


def _is_uart_busy_debug_step(step: dict[str, object]) -> bool:
    if step.get("kind") != "debug":
        return False
    run = config.debug_profile(str(step["target_profile"])).get("run")
    return isinstance(run, dict) and run.get("oracle_kind") == "fatal-uart-busy"


def _step_argv(step: dict[str, object], output: str) -> list[str]:
    kind = step["kind"]
    profile = str(step["target_profile"])
    if kind == "check":
        return ["./scaffold", "check", profile, "--output", output]
    if kind == "build":
        argv = [
            "./scaffold", "build", profile,
            "--mode", str(step.get("build_mode", "release")),
            "--cc", str(step.get("compiler", "gcc")),
            "--output", output,
        ]
        if step.get("force", False):
            argv.append("-f")
        return argv
    if kind == "production-artifacts":
        return ["./scaffold", "build", profile, "--mode", "release", "--output", output]
    if kind == "production-smoke":
        return ["python3", "tools/scaffold/production_runner.py", "<ProductionArtifactSet>", profile]
    if kind == "matrix":
        argv = ["./scaffold", "debug-matrix", profile, "--output", output]
        for expression in step.get("filters", []):
            argv.extend(("--filter", str(expression)))
        return argv
    return [
        "./scaffold", "debug", profile,
        "-P", str(step.get("build_policy", "ensure")),
        "--output", output,
    ]


def _production_artifact_set(
    release_profile: dict[str, object],
    build_profile: str,
    argv: list[str],
    log_path: Path,
    output_mode: str,
    timeout_seconds: float,
) -> tuple[common.CommandResult, dict[str, object] | None]:
    command = common.run_command(
        argv,
        log_path=log_path,
        execution_timeout=timeout_seconds,
        output_mode=output_mode,
        termination_timeout=15,
    )
    if command.exit_code != 0 or command.timed_out:
        return command, None
    compiler = "gcc"
    mode = "release"
    identity = build.identity_for(build_profile, compiler, mode)
    build_path = common.REPO_ROOT / "output/scaffold-results/build" / identity / "result.json"
    if not build_path.is_file():
        raise ValueError(f"Production BuildResult is missing: {build_path}")
    value = json.loads(build_path.read_text(encoding="utf-8"))
    if not isinstance(value, dict) or value.get("status") != "PASS":
        raise ValueError("Production BuildResult is not PASS")
    if value.get("profile") != build_profile or value.get("build_identity") != identity:
        raise ValueError("Production BuildResult identity mismatch")
    if value.get("profile_identity") != config.profile_identity("build", build_profile):
        raise ValueError("Production BuildResult profile identity mismatch")
    repository = common.git_identity()
    built_repository = value.get("repository")
    if not isinstance(built_repository, dict) \
            or built_repository.get("commit") != repository.get("commit") \
            or built_repository.get("content_identity") != repository.get("content_identity"):
        raise ValueError("Production BuildResult repository identity mismatch")
    artifacts = value.get("artifacts")
    if not isinstance(artifacts, list):
        raise ValueError("Production BuildResult has no artifacts")
    roles = {item.get("role"): item for item in artifacts if isinstance(item, dict)}
    if len(roles) != len(artifacts):
        raise ValueError("Production BuildResult has duplicate or invalid artifact roles")
    required = ("symbols", "efi", "production-init")
    filenames = {
        "symbols": "libzero.so",
        "efi": "zero.efi",
        "production-init": "production_init.bin",
    }
    if any(role not in roles for role in required):
        raise ValueError("Production BuildResult lacks required artifact roles")
    for role in required:
        item = roles[role]
        if type(item.get("bytes")) is not int or not isinstance(item.get("sha256"), str) \
                or re.fullmatch(r"[0-9a-f]{64}", str(item["sha256"])) is None:
            raise ValueError(f"Production BuildResult artifact identity is invalid: {role}")
        path = common.REPO_ROOT / str(item["path"])
        if not path.is_file():
            raise ValueError(f"Production BuildResult artifact is missing: {role}")
        observed = common.file_identity(path)
        if observed["bytes"] != item.get("bytes") \
                or observed["sha256"] != item.get("sha256"):
            raise ValueError(f"Production BuildResult artifact hash mismatch: {role}")
    ovmf_path = common.REPO_ROOT / str(release_profile["ovmf_path"])
    if not ovmf_path.is_file():
        raise ValueError(f"OVMF artifact is missing: {ovmf_path}")
    ovmf = dict(common.file_identity(ovmf_path))
    execution_inputs = {"ovmf": ovmf}
    archive_identity = common.value_identity({
        "schema": "scaffold.production-artifact-set.v1",
        "build_identity": identity,
        "build_profile": build_profile,
        "repository": repository,
        "execution_inputs": execution_inputs,
        "roles": {role: {
            "filename": filenames[role],
            "bytes": roles[role]["bytes"],
            "sha256": roles[role]["sha256"],
        } for role in required},
    })
    archive_parent = common.REPO_ROOT / "output/scaffold-releases"
    if _has_symlink_component(archive_parent):
        raise ValueError("ProductionArtifactSet archive path contains a symlink")
    archive_dir = archive_parent / archive_identity
    if archive_dir.exists():
        existing = _load_production_artifact_set(archive_dir, archive_identity)
        existing["manifest"] = str((archive_dir / "production-artifact-set.json").relative_to(common.REPO_ROOT))
        return command, existing
    archive_parent.mkdir(parents=True, exist_ok=True)
    staging_dir = Path(tempfile.mkdtemp(prefix=f".{archive_identity}.", dir=archive_parent))
    copied: list[dict[str, object]] = []
    try:
        for role in required:
            source = common.REPO_ROOT / str(roles[role]["path"])
            filename = filenames[role]
            staged = staging_dir / filename
            shutil.copyfile(source, staged)
            staged_identity = common.file_identity(staged)
            if staged_identity["bytes"] != roles[role]["bytes"] \
                    or staged_identity["sha256"] != roles[role]["sha256"]:
                raise ValueError(f"Production artifact changed while archiving: {role}")
            copied.append({
                "path": str((archive_dir / filename).relative_to(common.REPO_ROOT)),
                "bytes": staged_identity["bytes"],
                "sha256": staged_identity["sha256"],
                "role": role,
            })
        result = {
            "schema": "scaffold.production-artifact-set.v1",
            "identity": archive_identity,
            "build_identity": identity,
            "build_profile": build_profile,
            "repository": repository,
            "execution_inputs": execution_inputs,
            "artifacts": copied,
            "purpose": "validated-software-qemu-artifact",
        }
        common.write_json(staging_dir / "production-artifact-set.json", result)
        staging_dir.rename(archive_dir)
    except BaseException:
        shutil.rmtree(staging_dir, ignore_errors=True)
        raise
    result["manifest"] = str((archive_dir / "production-artifact-set.json").relative_to(common.REPO_ROOT))
    return command, result


def _load_production_artifact_set(archive_dir: Path, identity: str) -> dict[str, object]:
    if _has_symlink_component(archive_dir):
        raise ValueError("existing ProductionArtifactSet archive path contains a symlink")
    manifest = archive_dir / "production-artifact-set.json"
    try:
        value = json.loads(manifest.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError(f"invalid existing ProductionArtifactSet: {error}") from error
    if not isinstance(value, dict) or value.get("schema") != "scaffold.production-artifact-set.v1" \
            or value.get("identity") != identity:
        raise ValueError("existing ProductionArtifactSet identity mismatch")
    artifacts = value.get("artifacts")
    if not isinstance(artifacts, list) or len(artifacts) != 3:
        raise ValueError("existing ProductionArtifactSet artifact list is invalid")
    filenames = {
        "symbols": "libzero.so",
        "efi": "zero.efi",
        "production-init": "production_init.bin",
    }
    roles: dict[str, dict[str, object]] = {}
    for item in artifacts:
        if not isinstance(item, dict) or not isinstance(item.get("path"), str):
            raise ValueError("existing ProductionArtifactSet artifact entry is invalid")
        role = item.get("role")
        if role not in {"symbols", "efi", "production-init"} or role in roles:
            raise ValueError("existing ProductionArtifactSet artifact roles are invalid")
        if type(item.get("bytes")) is not int or not isinstance(item.get("sha256"), str) \
                or re.fullmatch(r"[0-9a-f]{64}", str(item["sha256"])) is None:
            raise ValueError("existing ProductionArtifactSet artifact identity is invalid")
        expected_path = archive_dir / filenames[str(role)]
        path = common.REPO_ROOT / item["path"]
        expected_relative = expected_path.relative_to(common.REPO_ROOT).as_posix()
        if item["path"] != expected_relative or path.is_symlink():
            raise ValueError("existing ProductionArtifactSet artifact path is not canonical")
        if not path.is_file() or common.file_identity(path) != {
                "path": item["path"], "bytes": item.get("bytes"),
                "sha256": item.get("sha256")}:
            raise ValueError(f"existing ProductionArtifactSet artifact hash mismatch: {path}")
        roles[str(role)] = {
            "filename": filenames[str(role)],
            "bytes": item.get("bytes"),
            "sha256": item.get("sha256"),
        }
    execution_inputs = value.get("execution_inputs")
    ovmf = execution_inputs.get("ovmf") if isinstance(execution_inputs, dict) \
        and set(execution_inputs) == {"ovmf"} else None
    if not isinstance(ovmf, dict) or set(ovmf) != {"path", "bytes", "sha256"} \
            or not isinstance(ovmf.get("path"), str):
        raise ValueError("existing ProductionArtifactSet execution inputs are invalid")
    ovmf_path = common.REPO_ROOT / ovmf["path"]
    if not ovmf_path.is_file() or common.file_identity(ovmf_path) != ovmf:
        raise ValueError("existing ProductionArtifactSet OVMF execution input changed")
    projection = {
        "schema": value["schema"],
        "build_identity": value.get("build_identity"),
        "build_profile": value.get("build_profile"),
        "repository": value.get("repository"),
        "execution_inputs": execution_inputs,
        "roles": roles,
    }
    if common.value_identity(projection) != identity:
        raise ValueError("existing ProductionArtifactSet content identity mismatch")
    return value


def _artifact(artifact_set: dict[str, object], role: str) -> dict[str, object]:
    artifacts = artifact_set.get("artifacts")
    if isinstance(artifacts, list):
        for item in artifacts:
            if isinstance(item, dict) and item.get("role") == role:
                return item
    raise ValueError(f"ProductionArtifactSet lacks {role}")


def _artifact_path(artifact_set: dict[str, object], role: str) -> str:
    return str(common.REPO_ROOT / str(_artifact(artifact_set, role)["path"]))


def _production_smoke_argv(profile: str, artifact_set: dict[str, object],
                           qemu_path: str) -> list[str]:
    if profile not in ("generic", "device-acceptance"):
        raise ValueError(f"unsupported archived production smoke profile: {profile}")
    expected_build = {
        "generic": "production-generic-acceptance",
        "device-acceptance": "production-device-acceptance-completion",
    }[profile]
    if artifact_set.get("build_profile") != expected_build:
        raise ValueError("ProductionArtifactSet profile does not match smoke profile")
    execution_inputs = artifact_set.get("execution_inputs")
    ovmf = execution_inputs.get("ovmf") if isinstance(execution_inputs, dict) else None
    if not isinstance(ovmf, dict) or not isinstance(ovmf.get("path"), str):
        raise ValueError("ProductionArtifactSet lacks OVMF execution input")
    ovmf_path = common.REPO_ROOT / ovmf["path"]
    if not ovmf_path.is_file() or common.file_identity(ovmf_path) != ovmf:
        raise ValueError("ProductionArtifactSet OVMF execution input changed")
    efi = _artifact(artifact_set, "efi")
    return [
        "python3",
        "tools/scaffold/production_runner.py",
        "--qemu-path", qemu_path,
        str(ovmf_path),
        _artifact_path(artifact_set, "efi"),
        str(efi["sha256"]),
        profile,
    ]


def _validate_production_receipt(
    receipt_dir: Path,
    profile: str,
    artifact_set: dict[str, object],
    run_spec_identity: str,
) -> dict[str, dict[str, str]]:
    if not (receipt_dir / "receipt-complete").is_file():
        raise ReceiptError("production runner receipt is incomplete")
    runner = read_runner_receipt(
        receipt_dir,
        expected_kind="production",
        run_spec_identity=run_spec_identity,
        artifact_set_identity=str(artifact_set["identity"]),
    )
    receipt = runner["receipt"]
    terminal = runner["terminal"]
    efi = _artifact(artifact_set, "efi")
    symbols = _artifact(artifact_set, "symbols")
    execution_inputs = artifact_set["execution_inputs"]
    assert isinstance(execution_inputs, dict)
    ovmf = execution_inputs["ovmf"]
    assert isinstance(ovmf, dict)
    expected = {
        "profile": profile,
        "efi_path": _artifact_path(artifact_set, "efi"),
        "efi_sha256": str(efi["sha256"]),
        "private_esp_sha256": str(efi["sha256"]),
        "ovmf_sha256": str(ovmf["sha256"]),
        "symbol_path": _artifact_path(artifact_set, "symbols"),
        "symbol_sha256": str(symbols["sha256"]),
    }
    for key, value in expected.items():
        if receipt.get(key) != value:
            raise ReceiptError(f"production runner receipt mismatch: {key}")
    if terminal.get("runner_exit_status") != "0" or terminal.get("qemu_status") != "0" \
            or terminal.get("exit_reason") != "production-acceptance":
        raise ReceiptError("production runner terminal status is not PASS")
    return runner


def _write_milestone_receipt(result_dir: Path, manifest: dict[str, object]) -> Path:
    production = [
        step["production_artifact_set"]
        for step in manifest["steps"]
        if isinstance(step, dict) and "production_artifact_set" in step
    ]
    by_profile = {
        item.get("build_profile"): item
        for item in production
        if isinstance(item, dict)
    }
    required = {
        "production-generic", "production-generic-acceptance",
        "production-device-acceptance", "production-device-acceptance-completion",
    }
    if set(by_profile) != required:
        raise ValueError("full milestone release requires shipping and acceptance-completion ProductionArtifactSets")
    path = result_dir / "milestone-receipt.json"
    common.write_json(path, {
        "schema": "scaffold.milestone-receipt.v1",
        "profile": manifest["profile"],
        "run_id": manifest["run_id"],
        "repository": manifest["repository"],
        "repository_stable": manifest.get("repository_stable"),
        "steps": manifest["steps"],
        "excluded": manifest["excluded"],
        "production_artifact_set": by_profile["production-generic"],
        "production_device_artifact_set": by_profile["production-device-acceptance"],
        "acceptance_artifact_sets": [
            by_profile["production-generic-acceptance"],
            by_profile["production-device-acceptance-completion"],
        ],
        "formal_hardware_release": False,
    })
    return path


def _clean_tree() -> bool:
    result = subprocess.run(
        ["git", "status", "--porcelain=v1", "--untracked-files=all"],
        cwd=common.REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return result.returncode == 0 and not result.stdout
