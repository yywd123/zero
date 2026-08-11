from __future__ import annotations

import os
import shutil
import argparse
from pathlib import Path

from capture import capture_evidence
import common
import config
import build
import image as image_builder


DEBUG_ENV_KEYS = (
    "BUILD_MODE", "CC", "OVMF_PATH", "PRODUCTION_INIT_PROFILE",
    "ZERO_QEMU_ACCEL", "ZERO_QEMU_CPU", "ZERO_QEMU_SMP", "ZERO_QEMU_TIMEOUT",
    "ZERO_TEST_SEED", "ZERO_TEST_ITERATIONS", "ZERO_TEST_INJECT_MASK",
    "ZERO_QEMU_TEST_PROFILE", "ZERO_QEMU_EXPECTED_TEST_COUNT",
    "ZERO_PRODUCTION_ADAPTER_REGRESSION", "ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY",
)

def register_cli_argparser(subcommands) -> None:
    debug_parser = subcommands.add_parser("debug", help="run and preserve a debug profile")
    debug_parser.add_argument("profile")
    debug_parser.add_argument("-P", "--build-policy", choices=("ensure", "reuse", "never"), default=None)
    debug_parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")
    debug_parser.add_argument("--image-result", type=Path, default=None)
    debug_parser.add_argument("--accel", choices=("tcg", "kvm"), default=None)
    debug_parser.add_argument("--cpu", default=None)
    debug_parser.add_argument("--smp", type=int, default=None)
    debug_parser.add_argument("--qemu-timeout", type=int, default=None)


def resolve_run_spec(profile: str, debug_profile: dict[str, object],
        argument: argparse.Namespace) -> tuple[dict[str, object] | None, dict[str, object]]:
    overrides: dict[str, object] = {}
    for argument_name, run_key in (
        ("accel", "qemu_accel"),
        ("cpu", "qemu_cpu"),
        ("smp", "qemu_smp"),
        ("qemu_timeout", "qemu_timeout_seconds"),
    ):
        value = getattr(argument, argument_name, None)
        if value is not None:
            overrides[run_key] = value
    run = debug_profile.get("run")
    if not overrides:
        return (dict(run) if isinstance(run, dict) else None), overrides
    if debug_profile.get("kind") != "integration" or not isinstance(run, dict):
        raise config.ConfigError(
            f"debug.{profile} does not accept QEMU RunSpec overrides"
        )
    resolved = dict(run)
    resolved.update(overrides)
    return config.normalize_debug_run(profile, resolved), overrides


def append_run_overrides(argv: list[str], overrides: dict[str, object]) -> None:
    for run_key, option in (
        ("qemu_accel", "--accel"),
        ("qemu_cpu", "--cpu"),
        ("qemu_smp", "--smp"),
        ("qemu_timeout_seconds", "--qemu-timeout"),
    ):
        if run_key in overrides:
            argv.extend((option, str(overrides[run_key])))

def run(argument : argparse.Namespace) -> int:
    profile = argument.profile
    output_mode = getattr(argument, "output", "live")

    try:
        debug_profile = config.debug_profile(profile)
    except config.ConfigError as error:
        print(f"debug: {error}")
        return 1
    try:
        run_spec, run_overrides = resolve_run_spec(profile, debug_profile, argument)
    except config.ConfigError as error:
        print(f"debug: {error}")
        return 1
    build_policy = getattr(argument, "build_policy", None) or str(debug_profile.get("build_policy", "ensure"))
    build_name = str(debug_profile.get("build", ""))
    compiler = str(debug_profile["compiler"])
    build_mode = str(debug_profile["build_mode"])
    is_host = debug_profile.get("kind") == "host"
    if not build_name and not is_host:
        print("debug: profile has no build dependency")
        return 1
    build_identity = build.identity_for(build_name, compiler, build_mode) if build_name else None
    build_result_path = (
        common.REPO_ROOT / "output" / "scaffold-results" / "build" / f"{build_identity}.json"
        if build_identity else None
    )
    reusable = bool(
        build_result_path and build_result_path.is_file()
        and _build_result_is_reusable(build_result_path, build_name, str(build_identity))
    )
    if build_name:
        if build_policy == "reuse" and not reusable:
            print(f"debug: no reusable BuildResult for {build_name}")
            return 1
        if build_policy == "ensure" and not reusable:
            status = build.run(argparse.Namespace(
                profile=build_name, cc=compiler, mode=build_mode, f=False, output=output_mode,
            ))
            if status != 0:
                return status

    run_id = common.new_run_id("debug")
    result_dir = common.make_result_dir("debug", run_id)
    evidence_dir = common.REPO_ROOT / "output" / "scaffold-runs" / run_id
    log_path = result_dir / "debug.log"
    runner = debug_profile.get("runner")
    if not isinstance(runner, list) or not all(isinstance(item, str) for item in runner):
        print("debug: runner must be an argv array")
        return 1
    command = list(runner)
    private_esp = result_dir / "esp"
    environment = common.controlled_environment()
    if isinstance(run_spec, dict):
        environment.update({
            "ZERO_QEMU_TEST_PROFILE": str(run_spec["profile"]),
            "ZERO_TEST_ITERATIONS": str(run_spec["iterations"]),
            "ZERO_TEST_SEED": str(run_spec["seed"]),
            "ZERO_TEST_INJECT_MASK": str(run_spec["inject_mask"]),
            "ZERO_QEMU_EXPECTED_TEST_COUNT": str(run_spec["expected_test_count"]),
            "ZERO_QEMU_ACCEL": str(run_spec["qemu_accel"]),
            "ZERO_QEMU_CPU": str(run_spec["qemu_cpu"]),
            "ZERO_QEMU_SMP": str(run_spec["qemu_smp"]),
            "ZERO_QEMU_TIMEOUT": str(run_spec["qemu_timeout_seconds"]),
            "ZERO_QEMU_REQUIRE_NO_SKIPS": "1" if run_spec["require_no_skips"] else "0",
            "ZERO_QEMU_REQUIRED_LOG": str(run_spec["required_log"]),
            "ZERO_QEMU_REQUIRE_SKIPS": "1" if run_spec["require_skips"] else "0",
            "ZERO_QEMU_EXPECTED_SKIP_NAMES": ",".join(run_spec["expected_skip_names"]),
            "ZERO_QEMU_REQUIRE_COMPLETE_TOPOLOGY": "1" if run_spec["require_complete_topology"] else "0",
            "ZERO_QEMU_EXPECT_FATAL_STOP": "1" if run_spec["oracle_kind"] == "fatal-stop" else "0",
            "ZERO_QEMU_FATAL_TRIGGER": str(run_spec["fatal_trigger"]),
            "ZERO_QEMU_FATAL_PANIC": str(run_spec["fatal_panic"]),
            "ZERO_QEMU_REQUIRE_FATAL_ACK": "1" if run_spec["require_fatal_ack"] else "0",
            "ZERO_QEMU_EXPECTED_FATAL_TARGETS": str(run_spec["expected_fatal_targets"]),
        })
    run_spec_identity = common.value_identity(run_spec) if isinstance(run_spec, dict) else None
    if run_spec_identity:
        environment["SCAFFOLD_RUN_SPEC_IDENTITY"] = run_spec_identity
        environment["SCAFFOLD_PYTHON_ORACLE"] = "1"
    prepare_manifest = None
    is_integration = debug_profile.get("kind") == "integration"
    if is_integration and isinstance(run_spec, dict):
        if build_result_path is None or not build_result_path.is_file():
            print("debug: integration staging requires a matching BuildResult")
            return 1
        build_result = json_load(build_result_path)
        payload = _artifact_path(build_result, "runtime-payload")
        efi = _artifact_path(build_result, "efi")
        if payload is None or efi is None:
            print("debug: BuildResult lacks required integration artifact roles")
            return 1
        esp_boot = private_esp / "efi" / "boot"
        esp_zero = private_esp / "efi" / "zero"
        esp_boot.mkdir(parents=True, exist_ok=False)
        esp_zero.mkdir(parents=True, exist_ok=False)
        shutil.copyfile(efi, esp_boot / "bootx64.efi")
        shutil.copyfile(payload, esp_zero / "ring3.bin")
        prepare_manifest = esp_zero / "test.mf"
        prepare = common.run_command(
            [
                "python3", "scripts/write-integration-test-manifest.py",
                str(prepare_manifest), str(payload), str(run_spec["iterations"]),
                str(run_spec["seed"]), str(run_spec["inject_mask"]), str(run_spec["profile"]),
            ],
            log_path=result_dir / "prepare.log", execution_timeout=120,
        )
        if prepare.exit_code != 0:
            print("debug: RunSpec manifest preparation failed")
            return 1
        ovmf_path = str(debug_profile.get("ovmf_path", "./OVMF_CODE_4M.fd"))
        ovmf = common.REPO_ROOT / ovmf_path
        if not ovmf.is_file():
            print(f"debug: OVMF artifact is missing: {ovmf_path}")
            return 1
        artifact_set = [
            {"role": artifact["role"], "sha256": artifact["sha256"], "bytes": artifact["bytes"]}
            for artifact in build_result["artifacts"]
        ]
        artifact_set.extend((
            dict(common.file_identity(prepare_manifest), role="runtime-manifest"),
            dict(common.file_identity(ovmf), role="ovmf"),
        ))
        image_result_argument = getattr(argument, "image_result", None)
        if image_result_argument is not None:
            image_result_path = image_result_argument if image_result_argument.is_absolute() \
                else common.REPO_ROOT / image_result_argument
            try:
                image_result = image_builder.verify_image_result(image_result_path, private_esp / "efi")
            except image_builder.ImageError as error:
                print(f"debug: {error}")
                return 1
            image_spec = image_result["spec"]
            assert isinstance(image_spec, dict)
            bindings = image_spec.get("bindings")
            if not isinstance(bindings, dict) or bindings.get("build_identity") != build_identity \
                    or bindings.get("run_spec_identity") != run_spec_identity:
                print("debug: ImageResult bindings do not match BuildResult and RunSpec")
                return 1
            image_artifact = image_result["artifact"]
            assert isinstance(image_artifact, dict)
            artifact_set.append({
                "role": "test-boot-media",
                "sha256": image_artifact["sha256"],
                "bytes": image_artifact["bytes"],
            })
            environment["SCAFFOLD_IMAGE_RESULT"] = str(image_result_path)
        artifact_set_identity = common.value_identity(sorted(artifact_set, key=lambda item: str(item["role"])))
        environment["SCAFFOLD_ARTIFACT_SET_IDENTITY"] = artifact_set_identity
        command.extend((ovmf_path, str(private_esp), str(run_spec["expected_test_count"]), str(efi)))
    environment["ZERO_QEMU_PRESERVE_DIR"] = str(evidence_dir)
    receipt_dir = result_dir / "runner-receipt"
    environment["ZERO_QEMU_RECEIPT_DIR"] = str(receipt_dir)
    debug_inputs = {key: environment[key] for key in DEBUG_ENV_KEYS if key in environment}
    if isinstance(run_spec, dict):
        debug_inputs["run_spec_identity"] = run_spec_identity
        debug_inputs["artifact_set_identity"] = environment.get("SCAFFOLD_ARTIFACT_SET_IDENTITY")
        debug_inputs["run_overrides"] = run_overrides
    rerun_argv = ["./scaffold", "debug", profile, "--build-policy", "ensure"]
    append_run_overrides(rerun_argv, run_overrides)
    image_result_argument = getattr(argument, "image_result", None)
    if image_result_argument is not None:
        rerun_argv.extend(("--image-result", str(image_result_argument)))
    manifest: dict[str, object] = {
        "schema": "scaffold.debug.v1",
        "run_id": run_id,
        "transaction": "debug",
        "profile": profile,
        "build_profile": build_name,
        "build_policy": build_policy,
        "build_result": str(build_result_path.relative_to(common.REPO_ROOT)) if build_result_path else None,
        "run_spec": run_spec,
        "run_spec_identity": run_spec_identity,
        "run_overrides": run_overrides,
        "run_overrides_identity": common.value_identity(run_overrides) if run_overrides else None,
        "artifact_set_identity": environment.get("SCAFFOLD_ARTIFACT_SET_IDENTITY"),
        "image_result": environment.get("SCAFFOLD_IMAGE_RESULT"),
        "prepared_manifest": str(prepare_manifest.relative_to(common.REPO_ROOT)) if prepare_manifest else None,
        "timeout_seconds": debug_profile["timeout_seconds"],
        "status": "RUNNING",
        "started_at": common.utc_now(),
        "repository": common.git_identity(),
        "host": common.host_identity()
        if isinstance(run_spec, dict) and run_spec.get("qemu_accel") == "kvm" else None,
        "command": command,
        "log": str(log_path.relative_to(common.REPO_ROOT)),
        "evidence_directory": str(evidence_dir.relative_to(common.REPO_ROOT)),
        "handler": None,
        "private_esp": str(private_esp.relative_to(common.REPO_ROOT))
        if is_integration else None,
        "inputs": debug_inputs,
        "rerun": common.shell_command(rerun_argv),
    }
    common.write_json(result_dir / "manifest.json", manifest)
    override_summary = "" if not run_overrides else " overrides=" + ",".join(
        f"{key}={value}" for key, value in run_overrides.items()
    )
    print(f"debug {profile}: starting{override_summary}", flush=True)
    try:
        command_result = common.run_command(
            command, log_path=log_path, execution_timeout=int(debug_profile["timeout_seconds"]), output_mode=output_mode,
            env=environment, termination_timeout=15,
        )
    except KeyboardInterrupt:
        capture = _finalize_evidence(
            evidence_dir, result_dir, run_id, profile, 130, receipt_dir=receipt_dir,
            run_spec_identity=run_spec_identity,
            artifact_set_identity=environment.get("SCAFFOLD_ARTIFACT_SET_IDENTITY"),
        )
        manifest.update(
            status="INTERRUPTED",
            finished_at=common.utc_now(),
            initial_signal="host-signal",
            evidence_preserved=capture is not None,
            capture=capture,
        )
        common.write_json(result_dir / "manifest.json", manifest)
        print("debug: interrupted; preservation result recorded")
        common.print_result_path(result_dir)
        return 130
    except OSError as error:
        manifest.update(status="ERROR", finished_at=common.utc_now(), launch_error=str(error))
        common.write_json(result_dir / "manifest.json", manifest)
        print(f"debug: could not launch {command[0]}: {error}")
        common.print_result_path(result_dir)
        return 1

    try:
        capture = _finalize_evidence(
            evidence_dir, result_dir, run_id, profile, command_result.exit_code,
            command_result.timed_out, receipt_dir=receipt_dir,
            run_spec_identity=run_spec_identity,
            artifact_set_identity=environment.get("SCAFFOLD_ARTIFACT_SET_IDENTITY"),
        )
    except Exception as error:
        manifest.update(
            status="ERROR",
            finished_at=common.utc_now(),
            exit_code=command_result.exit_code,
            duration_seconds=command_result.duration_seconds,
            analysis_error=f"{type(error).__name__}: {error}",
            evidence_preserved=(evidence_dir / "preservation-complete").is_file(),
        )
        common.write_json(result_dir / "manifest.json", manifest)
        print(f"debug: evidence analysis failed: {error}")
        common.print_result_path(result_dir)
        return 1
    preserved = (evidence_dir / "preservation-complete").is_file()
    runner_timed_out = bool(capture and capture["runner_timed_out"])
    identity_error = command_result.exit_code == 0 and capture is None and not is_host
    status = (
        "ERROR" if identity_error
        else "PASS" if command_result.exit_code == 0
        else "TIMEOUT" if command_result.timed_out or runner_timed_out
        else "FAIL"
    )
    manifest.update(
        status=status,
        finished_at=common.utc_now(),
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
    common.write_json(result_dir / "manifest.json", manifest)
    if not preserved and private_esp.is_dir():
        shutil.rmtree(private_esp)
    print(f"debug {profile}: {status}")
    if preserved:
        print(f"evidence: {evidence_dir.relative_to(common.REPO_ROOT)}")
    elif status == "PASS":
        print("evidence: successful temporary run cleaned by retention policy")
    else:
        print("evidence: unavailable (runner failed before creating a run directory)")
    common.print_result_path(result_dir)
    return 0 if status == "PASS" else 1


def _build_result_is_reusable(path: Path, profile: str, identity: str) -> bool:
    try:
        import json
        result = json_load(path)
        if result.get("status") != "PASS" or result.get("profile") != profile or result.get("build_identity") != identity:
            return False
        if result.get("profile_identity") != config.profile_identity("build", profile):
            return False
        inputs = result.get("inputs")
        if not isinstance(inputs, dict):
            return False
        repository = result.get("repository")
        if not isinstance(repository, dict):
            return False
        current = common.git_identity()
        if repository.get("commit") != current.get("commit") \
                or repository.get("content_identity") != current.get("content_identity"):
            return False
        artifacts = result.get("artifacts")
        if not isinstance(artifacts, list) or not artifacts:
            return False
        return all(
            isinstance(item, dict)
            and isinstance(item.get("path"), str)
            and (common.REPO_ROOT / item["path"]).is_file()
            and common.file_identity(common.REPO_ROOT / item["path"])["sha256"] == item.get("sha256")
            for item in artifacts
        )
    except (OSError, ValueError, TypeError, KeyError):
        return False


def json_load(path: Path) -> dict[str, object]:
    import json
    value = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(value, dict):
        raise ValueError("JSON result must be an object")
    return value


def _artifact_path(result: dict[str, object], role: str) -> Path | None:
    artifacts = result.get("artifacts")
    if not isinstance(artifacts, list):
        return None
    for artifact in artifacts:
        if isinstance(artifact, dict) and artifact.get("role") == role and isinstance(artifact.get("path"), str):
            return common.REPO_ROOT / artifact["path"]
    return None


def _finalize_evidence(
    evidence_dir: Path,
    result_dir: Path,
    run_id: str,
    profile: str,
    exit_code: int,
    timed_out: bool = False,
    receipt_dir: Path | None = None,
    run_spec_identity: str | None = None,
    artifact_set_identity: str | None = None,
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
            "saved_at": common.utc_now(),
            "source_directory": str(evidence_dir.relative_to(common.REPO_ROOT)),
        }
        common.write_json(evidence_dir / "scaffold-evidence.json", evidence_manifest)
    return capture_evidence(
        evidence_dir,
        result_dir,
        exit_code=exit_code,
        timed_out=timed_out,
        run_id=run_id,
        profile=profile,
        symbol_file=None,
        receipt_dir=receipt_source,
        run_spec_identity=run_spec_identity,
        artifact_set_identity=artifact_set_identity,
    )
