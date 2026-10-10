from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import tempfile
import time
import uuid
from pathlib import Path
from typing import TYPE_CHECKING

import build
import build_output
from capture import ReceiptError, read_runner_receipt
import common
import config
import debug
import matrix
import prepare_model
import production_runner

if TYPE_CHECKING:
    import prepared_input


def _has_symlink_component(path: Path) -> bool:
    relative = path.relative_to(common.REPO_ROOT)
    return any(common.REPO_ROOT.joinpath(*relative.parts[:depth]).is_symlink()
               for depth in range(1, len(relative.parts) + 1))


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("release", help="run a release acceptance profile")
    parser.add_argument("profile", nargs="?", default="milestone")
    parser.add_argument("--only", action="append", default=[], metavar="STEP")
    parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def _firmware_consumers(steps: list) -> list[dict[str, str]]:
    consumers: list[dict[str, str]] = []
    for step in steps:
        assert isinstance(step, dict)
        inputs = step.get("execution_inputs")
        firmware = inputs.get("firmware") if isinstance(inputs, dict) else None
        if not isinstance(firmware, dict):
            continue
        resource = str(firmware["resource"])
        step_id = str(step["id"])
        if step["kind"] == "matrix":
            profile = config.matrix_profile(str(step["target_profile"]))
            instances = matrix._instances(profile, [str(item) for item in step.get("filters", [])])
            consumers.extend({
                "consumer_key": matrix.consumer_key(step_id, index, overrides),
                "step_id": step_id,
                "resource_name": resource,
            } for index, overrides in enumerate(instances, 1))
        else:
            consumers.append({
                "consumer_key": step_id,
                "step_id": step_id,
                "resource_name": resource,
            })
    if len({item["consumer_key"] for item in consumers}) != len(consumers):
        raise config.ConfigError("Release firmware consumer keys are not unique")
    return consumers


def _firmware_edges(consumers: list[dict[str, str]]) -> list[dict[str, object]]:
    resources = config.prepare_resources()
    return [{
        "consumer_key": item["consumer_key"],
        "slot": "firmware",
        "resource_name": item["resource_name"],
        "resource_identity": resources[item["resource_name"]].identity.encode(),
        "prepare_policy": "reuse",
        "network_policy": "deny",
        "status": "NOT_REACHED",
        "failure_reason": "STEP_NOT_REACHED",
        "preparation_record_identity": None,
        "qemu_argv_identity": None,
    } for item in consumers]


def _preflight_firmware(edges: list[dict[str, object]]) -> None:
    if not edges:
        return
    import prepare_store

    resources = config.prepare_resources()
    observed: set[str] = set()
    store = prepare_store.PrepareStore(common.REPO_ROOT)
    for edge in edges:
        identity_text = str(edge["resource_identity"])
        if identity_text in observed:
            continue
        name = str(edge["resource_name"])
        resource = store.reuse_resource(name, identity_text)
        with resource.lock(exclusive=False):
            descriptor = resource.open_object_locked()
            os.close(descriptor)
        observed.add(identity_text)


def _fresh_firmware(
    edge: dict[str, object],
) -> prepared_input.PreparedInput:
    import prepared_input
    import prepare_store

    identity = prepare_model.parse_resource_identity(edge["resource_identity"])
    store = prepare_store.PrepareStore(common.REPO_ROOT)
    resource = store.reuse_resource(str(edge["resource_name"]), identity.encode())
    prepared: prepared_input.PreparedInput | None = None
    try:
        with resource.lock(exclusive=False):
            descriptor = resource.open_object_locked()
            try:
                prepared = prepared_input.prepare_file_v1(
                    descriptor, identity,
                    memfd_name=f"zero-release-{edge['consumer_key']}-firmware",
                )
            finally:
                os.close(descriptor)
    except BaseException:
        if prepared is not None:
            try:
                prepared.close()
            except BaseException:
                pass
        raise
    assert prepared is not None
    return prepared


def _ready_edge(edge: dict[str, object], evidence: object) -> bool:
    if not isinstance(evidence, dict):
        return False
    record = evidence.get("preparation_record_identity")
    argv = evidence.get("qemu_argv_identity")
    if any(
        not isinstance(value, str) or re.fullmatch(r"[0-9a-f]{64}", value) is None
        for value in (record, argv)
    ):
        return False
    edge.update(
        status="READY", failure_reason=None,
        preparation_record_identity=record, qemu_argv_identity=argv,
    )
    return True


def _failed_edge(edge: dict[str, object], reason: str) -> None:
    edge.update(
        status="FAILED", failure_reason=reason,
        preparation_record_identity=None, qemu_argv_identity=None,
    )


def _update_matrix_edges(
    instance_results: list[dict[str, object]],
    edges_by_key: dict[str, dict[str, object]],
) -> None:
    for item in instance_results:
        edge = edges_by_key[str(item["consumer_key"])]
        if item.get("error") is not None:
            _failed_edge(edge, "HANDOFF_ERROR")
        elif not _ready_edge(edge, item.get("firmware_evidence")):
            _failed_edge(edge, "RECORD_ERROR")


def _firmware_failure_reason(error: BaseException, *, preflight: bool) -> str:
    names = {type(error).__name__}
    cause = error.__cause__
    while cause is not None:
        names.add(type(cause).__name__)
        cause = cause.__cause__
    if "PrepareUnlockError" in names:
        return "UNLOCK_FAILED"
    if names & {"PrepareStoreInvalid", "PrepareObjectInvalid"}:
        return "STORE_INVALID"
    if names & {"PrepareStoreUnavailable", "PrepareLockUnavailable"}:
        return "LOCK_UNAVAILABLE"
    if names & {"FileNotFoundError"}:
        return "UNSATISFIED"
    return "PREFLIGHT_UNAVAILABLE" if preflight else "HANDOFF_ERROR"


def _seal_manifest(manifest: dict[str, object]) -> None:
    manifest.pop("identity", None)
    manifest["identity"] = common.value_identity(manifest)


def _resolve_steps(
    steps: list[dict[str, object]], requested: list[str],
) -> tuple[list[str], list[dict[str, object]]]:
    by_id = {str(step["id"]): step for step in steps}
    requested_steps = list(dict.fromkeys(requested))
    unknown = set(requested_steps) - set(by_id)
    if unknown:
        raise config.ConfigError("unknown steps: " + ", ".join(sorted(unknown)))
    selected = set(by_id) if not requested_steps else set(requested_steps)
    pending = list(selected)
    while pending:
        step_id = pending.pop()
        for prerequisite in by_id[step_id].get("prerequisites", []):
            if prerequisite not in selected:
                selected.add(str(prerequisite))
                pending.append(str(prerequisite))

    ordered: list[dict[str, object]] = []
    emitted: set[str] = set()
    while len(emitted) != len(selected):
        ready = [
            step for step in steps
            if step["id"] in selected and step["id"] not in emitted
            and all(item in emitted for item in step.get("prerequisites", []))
        ]
        if not ready:
            raise config.ConfigError("release prerequisite graph contains a cycle")
        for step in ready:
            emitted.add(str(step["id"]))
            ordered.append(step)
    return requested_steps, ordered


def run(arguments: argparse.Namespace) -> int:
    try:
        profile = config.release_profile(arguments.profile)
    except config.ConfigError as error:
        print(f"release: {error}")
        return 1
    configured_steps = profile["steps"]
    assert isinstance(configured_steps, list)
    known = {str(step["id"]) for step in configured_steps if isinstance(step, dict)}
    try:
        requested_steps, steps = _resolve_steps(configured_steps, arguments.only)
    except config.ConfigError as error:
        print("release: unknown steps:")
        print(f"  {error}")
        print("release: available steps:")
        for step_id in sorted(known):
            print(f"  {step_id}")
        return 1
    partial = bool(requested_steps)
    expanded_steps = [str(step["id"]) for step in steps]
    try:
        consumers = _firmware_consumers(steps)
        firmware_edges = _firmware_edges(consumers)
    except config.ConfigError as error:
        print(f"release: {error}")
        return 1

    run_id = common.new_run_id("release")
    result_dir = common.make_result_dir("release", run_id)
    manifest: dict[str, object] = {
        "schema": "scaffold.release-result.v1",
        "run_id": run_id,
        "transaction": "release",
        "profile": arguments.profile,
        "profile_identity": config.profile_identity("release", arguments.profile),
        "status": "RUNNING",
        "partial": partial,
        "requested_steps": requested_steps,
        "expanded_steps": expanded_steps,
        "started_at": common.utc_now(),
        "repository": None,
        "excluded": profile["excluded"],
        "steps": [],
        "firmware_edges": firmware_edges,
    }
    common.write_json(result_dir / "manifest.json", manifest)
    try:
        _preflight_firmware(firmware_edges)
    except (OSError, RuntimeError, ImportError) as error:
        for edge in firmware_edges:
            _failed_edge(edge, _firmware_failure_reason(error, preflight=True))
        manifest.update(
            status="FAIL", finished_at=common.utc_now(),
            preflight_error=str(error), firmware_edges=firmware_edges,
        )
        _seal_manifest(manifest)
        common.write_json(result_dir / "manifest.json", manifest)
        print(f"release: firmware preflight failed: {error}")
        common.print_result_path(result_dir)
        return 1
    if profile["require_clean"] and not partial and not _clean_tree():
        print("release: full release requires a clean Git worktree")
        manifest.update(status="FAIL", finished_at=common.utc_now())
        _seal_manifest(manifest)
        common.write_json(result_dir / "manifest.json", manifest)
        common.print_result_path(result_dir)
        return 1
    start_repository = common.git_identity()
    manifest["repository"] = start_repository
    common.write_json(result_dir / "manifest.json", manifest)
    edges_by_key = {str(edge["consumer_key"]): edge for edge in firmware_edges}
    consumer_step_by_key = {
        item["consumer_key"]: item["step_id"] for item in consumers
    }
    results: list[dict[str, object]] = []
    release_artifact_set: dict[str, object] | None = None
    for index, step in enumerate(steps, 1):
        assert isinstance(step, dict)
        step_id = str(step["id"])
        argv = _step_argv(step, arguments.output)
        production: dict[str, object] | None = None
        production_receipt: dict[str, dict[str, object]] | None = None
        debug_receipt: dict[str, object] | None = None
        cleanup_error: BaseException | None = None
        active_edge = edges_by_key.get(step_id)
        matrix_arguments: argparse.Namespace | None = None
        print(f"release [{index:02d}/{len(steps):02d}] {step_id} ...", flush=True)
        try:
            if step["kind"] == "production-artifacts":
                command, production = _production_artifact_set(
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
                assert active_edge is not None
                firmware = _fresh_firmware(active_edge)
                expected_record_identity = firmware.record_identity
                started = time.monotonic()
                try:
                    command = production_runner.run_internal(
                        qemu_path=str(profile["qemu_path"]),
                        prepared_firmware=firmware,
                        efi=Path(_artifact_path(release_artifact_set, "efi")),
                        expected_hash=str(_artifact(release_artifact_set, "efi")["sha256"]),
                        profile=str(step["target_profile"]),
                        environment=environment,
                        log_path=result_dir / f"{index:02d}-{step_id}.log",
                        output_mode=arguments.output,
                    )
                except BaseException:
                    try:
                        firmware.close()
                    except BaseException:
                        pass
                    raise
                else:
                    try:
                        firmware.close()
                    except BaseException as error:
                        cleanup_error = error
                command = common.CommandResult(
                    argv, command.exit_code, time.monotonic() - started,
                    command.timed_out,
                )
                if (receipt_dir / "receipt-complete").is_file():
                    try:
                        production_receipt = _validate_production_receipt(
                            receipt_dir,
                            str(step["target_profile"]),
                            release_artifact_set,
                            config.profile_identity("release", arguments.profile),
                        )
                    except ReceiptError:
                        _failed_edge(active_edge, "RECORD_ERROR")
                        raise
                    assert production_receipt is not None
                    receipt = production_receipt["receipt"]
                    evidence = {
                        "preparation_record_identity": receipt.get(
                            "firmware_preparation_identity"),
                        "qemu_argv_identity": receipt.get("qemu_argv_identity"),
                    }
                    if evidence["preparation_record_identity"] != expected_record_identity \
                            or not _ready_edge(active_edge, evidence):
                        _failed_edge(active_edge, "RECORD_ERROR")
                else:
                    _failed_edge(active_edge, "HANDOFF_ERROR")
            elif step["kind"] == "debug" and active_edge is not None:
                firmware = _fresh_firmware(active_edge)
                namespace = _debug_namespace(step, arguments.output)
                started = time.monotonic()
                try:
                    debug_status = debug.run(
                        namespace, release_firmware=firmware,
                        release_execution_inputs=step["execution_inputs"],
                    )
                except BaseException:
                    try:
                        firmware.close()
                    except BaseException:
                        pass
                    raise
                else:
                    try:
                        firmware.close()
                    except BaseException as error:
                        cleanup_error = error
                command = common.CommandResult(
                    argv, debug_status, time.monotonic() - started, False,
                )
                if not _ready_edge(active_edge, namespace.firmware_evidence):
                    _failed_edge(active_edge, "HANDOFF_ERROR")
                if _is_uart_busy_debug_step(step) and isinstance(namespace.result_path, Path):
                    debug_receipt = _debug_receipt_path(namespace.result_path)
            elif step["kind"] == "matrix" and step.get("execution_inputs") is not None:
                matrix_arguments = argparse.Namespace(
                    profile=str(step["target_profile"]), output=arguments.output,
                    filter=list(step.get("filters", [])), continue_on_error=False,
                )

                def firmware_factory(consumer_key: str) -> prepared_input.PreparedInput:
                    return _fresh_firmware(edges_by_key[consumer_key])

                started = time.monotonic()
                matrix_status = matrix.run(
                    matrix_arguments,
                    release_firmware_factory=firmware_factory,
                    release_consumer_prefix=step_id,
                    release_execution_inputs=step["execution_inputs"],
                )
                command = common.CommandResult(
                    argv, matrix_status, time.monotonic() - started, False,
                )
                _update_matrix_edges(
                    matrix_arguments.instance_results, edges_by_key,
                )
            else:
                command = common.run_command(
                    argv,
                    log_path=result_dir / f"{index:02d}-{step_id}.log",
                    execution_timeout=float(step["timeout_seconds"]),
                    output_mode=arguments.output,
                    termination_timeout=15,
                )
        except KeyboardInterrupt:
            matrix_results = getattr(
                matrix_arguments, "instance_results", [],
            )
            _update_matrix_edges(matrix_results, edges_by_key)
            if active_edge is not None and active_edge["status"] == "NOT_REACHED":
                _failed_edge(active_edge, "HANDOFF_ERROR")
            manifest.update(
                status="INTERRUPTED", finished_at=common.utc_now(),
                steps=results, firmware_edges=firmware_edges,
            )
            _seal_manifest(manifest)
            common.write_json(result_dir / "manifest.json", manifest)
            common.print_result_path(result_dir)
            return 130
        except (OSError, ValueError, ReceiptError, RuntimeError, ImportError) as error:
            if active_edge is not None and active_edge["status"] == "NOT_REACHED":
                _failed_edge(active_edge, _firmware_failure_reason(error, preflight=False))
            results.append({"id": step_id, "kind": step["kind"], "status": "ERROR", "error": str(error), "argv": argv})
            break
        if cleanup_error is not None and active_edge is not None:
            _failed_edge(active_edge, "HANDOFF_ERROR")
        status = "PASS" if command.exit_code == 0 and not command.timed_out else "FAIL"
        if cleanup_error is not None:
            status = "FAIL"
        if active_edge is not None and active_edge["status"] != "READY":
            status = "FAIL"
        if step["kind"] == "matrix" and step.get("execution_inputs") is not None \
                and any(
                    edge["status"] != "READY"
                    for edge in firmware_edges
                    if consumer_step_by_key[str(edge["consumer_key"])] == step_id
                ):
            status = "FAIL"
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
        if cleanup_error is not None:
            step_result["cleanup_error"] = {
                "type": type(cleanup_error).__name__,
                "message": str(cleanup_error),
            }
        results.append(step_result)
        print(f"release [{index:02d}/{len(steps):02d}] {step_id}: {status}")
        if status != "PASS":
            break
    passed = len(results) == len(steps) and all(result["status"] == "PASS" for result in results)
    passed = passed and all(edge["status"] == "READY" for edge in firmware_edges)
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
        firmware_edges=firmware_edges,
    )
    if passed and not partial:
        try:
            receipt = _write_milestone_receipt(result_dir, manifest)
            manifest["milestone_receipt"] = str(receipt.relative_to(common.REPO_ROOT))
        except (OSError, ValueError) as error:
            passed = False
            status = "FAIL"
            manifest.update(status=status, receipt_error=str(error))
    _seal_manifest(manifest)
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
    return _debug_receipt_path(result_path)


def _debug_receipt_path(result_path: Path) -> dict[str, object]:
    try:
        manifest = json.loads((result_path / "manifest.json").read_text(encoding="utf-8"))
        capture = manifest["capture"]
        return {
            "result": str(result_path.relative_to(common.REPO_ROOT)),
            "runner_receipt": capture["runner_receipt"],
            "runner_terminal": capture["runner_terminal"],
            "serial": capture["serial"],
            "active_manifest": capture["active_manifest"],
            "active_payload": capture["active_payload"],
        }
    except (KeyError, OSError, TypeError, json.JSONDecodeError) as error:
        raise ReceiptError(f"debug step receipt is malformed: {error}") from error


def _debug_namespace(step: dict[str, object], output: str) -> argparse.Namespace:
    return argparse.Namespace(
        profile=str(step["target_profile"]),
        build_policy=str(step.get("build_policy", "ensure")),
        output=output, image_result=None, accel=None, cpu=None, smp=None,
        qemu_timeout=None, seed=None, iterations=None, inject=None,
        test_compiler=None, test_mode=None, launch_gdb_on_fault=False,
        network_policy=None, add_source=[],
    )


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
        return ["internal", "production-efi-ready", profile]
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
    namespace = build.namespace_for(build_profile, compiler, mode)
    build_path = common.REPO_ROOT / "output/scaffold-results/build" / identity / "result.json"
    if not build_path.is_file():
        raise ValueError(f"Production BuildResult is missing: {build_path}")
    try:
        value = build_output.snapshot_build_result(
            namespace,
            build_path,
            profile=build_profile,
            build_identity=identity,
            required_roles=("symbols", "efi", "root-bundle"),
            snapshot_root=log_path.parent / f"build-inputs-{uuid.uuid4().hex}",
        )
    except build_output.BuildOutputError as error:
        raise ValueError(str(error)) from error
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
    required = ("symbols", "efi", "root-bundle")
    filenames = {
        "symbols": "libzero.so",
        "efi": "zero.efi",
        "root-bundle": "root.bnd",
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
    execution_inputs = _production_execution_inputs()
    closure = None
    if "root-bundle" in roles:
        import kernel_closure
        closure = kernel_closure.validate(value.get("kernel_closure"), artifacts)
    archive_identity = common.value_identity({
        "schema": "scaffold.production-artifact-set.v1",
        "build_identity": identity,
        "build_profile": build_profile,
        "repository": repository,
        "roles": {role: {
            "filename": filenames[role],
            "bytes": roles[role]["bytes"],
            "sha256": roles[role]["sha256"],
        } for role in required},
        "execution_inputs": execution_inputs,
        "kernel_closure": closure,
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
            "artifacts": copied,
            "execution_inputs": execution_inputs,
            "kernel_closure": closure,
            "purpose": "validated-software-qemu-artifact",
        }
        common.write_json(staging_dir / "production-artifact-set.json", result)
        if closure is not None:
            common.write_json(staging_dir / "kernel-closure.json", closure)
        staging_dir.rename(archive_dir)
    except BaseException:
        shutil.rmtree(staging_dir, ignore_errors=True)
        raise
    result["manifest"] = str((archive_dir / "production-artifact-set.json").relative_to(common.REPO_ROOT))
    _load_production_artifact_set(archive_dir, archive_identity)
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
    if value.get("execution_inputs") != _production_execution_inputs():
        raise ValueError("existing ProductionArtifactSet execution inputs are invalid")
    filenames = {
        "symbols": "libzero.so",
        "efi": "zero.efi",
        "root-bundle": "root.bnd",
    }
    roles: dict[str, dict[str, object]] = {}
    for item in artifacts:
        if not isinstance(item, dict) or not isinstance(item.get("path"), str):
            raise ValueError("existing ProductionArtifactSet artifact entry is invalid")
        role = item.get("role")
        if role not in {"symbols", "efi", "root-bundle"} or role in roles:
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
    if set(roles) != {"symbols", "efi", "root-bundle"}:
        raise ValueError("existing ProductionArtifactSet role combination is invalid")
    closure = value.get("kernel_closure")
    import kernel_closure
    closure = kernel_closure.validate(closure, artifacts)
    try:
        archived_closure = json.loads((archive_dir / "kernel-closure.json").read_text())
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError("archived Kernel closure missing or malformed") from error
    if archived_closure != closure:
        raise ValueError("archived Kernel closure mismatch")
    projection = {
        "schema": value["schema"],
        "build_identity": value.get("build_identity"),
        "build_profile": value.get("build_profile"),
        "repository": value.get("repository"),
        "roles": roles,
        "execution_inputs": value.get("execution_inputs"),
    }
    if "kernel_closure" in value:
        projection["kernel_closure"] = closure
    if common.value_identity(projection) != identity:
        raise ValueError("existing ProductionArtifactSet content identity mismatch")
    return value


def _production_execution_inputs() -> dict[str, object]:
    return {
        "firmware": {
            "input_owner": "release-readonly-prepared-resource",
            "resource": "ovmf",
            "consumer_role": "qemu-pflash-code",
            "resource_identity": config.prepare_resources()["ovmf"].identity.encode(),
        },
    }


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
    del qemu_path
    if profile not in ("generic", "device-acceptance"):
        raise ValueError(f"unsupported archived production smoke profile: {profile}")
    expected_build = {
        "generic": "production-generic-acceptance",
        "device-acceptance": "production-device-acceptance-completion",
    }[profile]
    if artifact_set.get("build_profile") != expected_build:
        raise ValueError("ProductionArtifactSet profile does not match smoke profile")
    efi = _artifact(artifact_set, "efi")
    return [
        "internal", "production-efi-ready", profile,
        _artifact_path(artifact_set, "efi"),
        str(efi["sha256"]),
    ]


def _validate_production_receipt(
    receipt_dir: Path,
    profile: str,
    artifact_set: dict[str, object],
    run_spec_identity: str,
) -> dict[str, dict[str, object]]:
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
    firmware = config.prepare_resources()["ovmf"].identity
    expected = {
        "profile": profile,
        "efi_path": _artifact_path(artifact_set, "efi"),
        "efi_sha256": str(efi["sha256"]),
        "private_esp_sha256": str(efi["sha256"]),
        "ovmf_sha256": firmware.sha256,
        "symbol_path": _artifact_path(artifact_set, "symbols"),
        "symbol_sha256": str(symbols["sha256"]),
    }
    for key, value in expected.items():
        if receipt.get(key) != value:
            raise ReceiptError(f"production runner receipt mismatch: {key}")
    if "ovmf_path" in receipt \
            or receipt.get("firmware_owner") != "prepared-resource" \
            or receipt.get("firmware_identity") != firmware.encode() \
            or any(
                not isinstance(receipt.get(key), str)
                or re.fullmatch(r"[0-9a-f]{64}", str(receipt[key])) is None
                for key in ("firmware_preparation_identity", "qemu_argv_identity")
            ):
        raise ReceiptError("production runner prepared firmware receipt is invalid")
    if terminal.get("runner_exit_status") != "0" or terminal.get("qemu_status") != "0" \
            or terminal.get("exit_reason") != "root-main-thread-exit":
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
