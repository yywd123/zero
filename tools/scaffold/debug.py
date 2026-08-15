from __future__ import annotations

import os
import secrets
import shutil
import argparse
import uuid
from pathlib import Path

from capture import DIAGNOSTIC_NO_PASS_OUTCOMES, capture_evidence
import common
import config
import build
import image as image_builder
import integration_manifest
import integration_runner
import production_runner
import host_tests
import catalog
import conditions


DEBUG_ENV_KEYS = (
    "BUILD_MODE", "CC", "OVMF_PATH", "PRODUCTION_INIT_PROFILE",
    "SCAFFOLD_ATTEMPT_UUID", "SCAFFOLD_BUILD_IDENTITY",
    "ZERO_QEMU_ACCEL", "ZERO_QEMU_CPU", "ZERO_QEMU_SMP", "ZERO_QEMU_TIMEOUT",
    "ZERO_QEMU_DIAGNOSTIC_DEADLINE",
    "ZERO_TEST_SEED", "ZERO_TEST_ITERATIONS", "ZERO_TEST_INJECT",
    "ZERO_QEMU_TEST_PROFILE", "ZERO_QEMU_TERMINAL_POLICY", "ZERO_QEMU_EXPECTED_TEST_COUNT",
    "ZERO_QEMU_EXPECT_FATAL_UART_BUSY",
    "ZERO_PRODUCTION_ADAPTER_REGRESSION", "ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY",
    "ZERO_PRODUCTION_REQUIRE_VTD_DENY_ALL", "ZERO_PRODUCTION_EXPECT",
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
    debug_parser.add_argument("--seed", type=int, default=None)
    debug_parser.add_argument("--iterations", type=int, default=None)
    debug_parser.add_argument("--inject", default=None)
    debug_parser.add_argument("--test-compiler", choices=("gcc", "clang"), default=None)
    debug_parser.add_argument("--test-mode", choices=("debug", "release"), default=None)
    debug_parser.add_argument(
        "--launch-gdb-on-fault", action="store_true",
        help="attach GDB after a failing or panic terminal dump",
    )


def resolve_run_spec(profile: str, debug_profile: dict[str, object],
        argument: argparse.Namespace, discovered_count: int | None = None) -> tuple[dict[str, object] | None, dict[str, object]]:
    overrides: dict[str, object] = {}
    for argument_name, run_key in (
        ("accel", "qemu_accel"),
        ("cpu", "qemu_cpu"),
        ("smp", "qemu_smp"),
        ("qemu_timeout", "qemu_timeout_seconds"),
        ("seed", "seed"),
        ("iterations", "iterations"),
    ):
        value = getattr(argument, argument_name, None)
        if value is not None:
            overrides[run_key] = value
    if getattr(argument, "inject", None) is not None:
        overrides["inject"] = [item for item in argument.inject.split(",") if item]
    run = debug_profile.get("run")
    resolved = dict(run) if isinstance(run, dict) else None
    if resolved is not None and discovered_count is not None:
        resolved["discovered_test_count"] = discovered_count
    if resolved is not None and resolved.get("seed") is None:
        resolved["seed"] = secrets.randbelow(0x100000000)
    if not overrides:
        return resolved, overrides
    if debug_profile.get("kind") != "integration" or not isinstance(run, dict):
        raise config.ConfigError(
            f"debug.{profile} does not accept QEMU RunSpec overrides"
        )
    assert resolved is not None
    resolved.update(overrides)
    return config.normalize_debug_run(profile, resolved), overrides


def append_run_overrides(argv: list[str], overrides: dict[str, object]) -> None:
    for run_key, option in (
        ("qemu_accel", "--accel"),
        ("qemu_cpu", "--cpu"),
        ("qemu_smp", "--smp"),
        ("qemu_timeout_seconds", "--qemu-timeout"),
        ("seed", "--seed"),
        ("iterations", "--iterations"),
        ("inject", "--inject"),
    ):
        if run_key in overrides:
            value = overrides[run_key]
            argv.extend((option, ",".join(value) if isinstance(value, list) else str(value)))


def _run_backend(
    backend: str,
    profile: dict[str, object],
    run_spec: dict[str, object] | None,
    command: list[str],
    log_path: Path,
    output_mode: str,
    environment: dict[str, str],
    private_esp: Path,
    efi: Path | None,
    symbols: Path | None,
) -> common.CommandResult:
    if backend == "integration-qemu":
        if run_spec is None or efi is None or symbols is None:
            raise OSError("integration backend requires a RunSpec, EFI, and symbols artifact")
        return integration_runner.run_internal(
            qemu_path=str(profile["qemu_path"]),
            ovmf=common.REPO_ROOT / str(profile["ovmf_path"]),
            source_esp=private_esp,
            efi=efi,
            expected_test_count=int(run_spec["discovered_test_count"]),
            environment=environment,
            log_path=log_path,
            output_mode=output_mode,
            symbols=symbols,
        )
    if backend == "production-efi-ready":
        if efi is None:
            raise OSError("production backend requires an EFI artifact")
        return production_runner.run_internal(
            qemu_path=str(profile["qemu_path"]),
            ovmf=common.REPO_ROOT / str(profile["ovmf_path"]),
            efi=efi,
            expected_hash=common.sha256_file(efi),
            profile=str(environment.get("PRODUCTION_INIT_PROFILE", "generic")),
            environment=environment,
            log_path=log_path,
            output_mode=output_mode,
        )
    if backend == "host-unittest":
        return host_tests.run_unittest_internal(
            str(profile.get("test_compiler", "gcc")), str(profile.get("test_mode", "debug")),
            log_path=log_path, output_mode=output_mode,
        )
    if backend.startswith("host-"):
        return host_tests.run_internal(
            backend.removeprefix("host-"), log_path=log_path, output_mode=output_mode,
        )
    raise OSError(f"unknown Scaffold debug backend: {backend}")

def run(argument : argparse.Namespace) -> int:
    profile = argument.profile
    output_mode = getattr(argument, "output", "live")

    try:
        debug_profile = config.debug_profile(profile)
    except config.ConfigError as error:
        print(f"debug: {error}")
        return 1
    launch_gdb = bool(getattr(argument, "launch_gdb_on_fault", False))
    if launch_gdb and debug_profile.get("kind") != "integration":
        print("debug: --launch-gdb-on-fault requires an integration profile")
        return 1
    profile_overrides = {
        key: getattr(argument, key)
        for key in ("test_compiler", "test_mode")
        if getattr(argument, key, None) is not None
    }
    if profile_overrides:
        if debug_profile.get("kind") != "host" or debug_profile.get("backend") != "host-unittest":
            print(f"debug: profile {profile} does not accept host unittest overrides")
            return 1
        debug_profile.update(profile_overrides)
    discovered_count = None
    build_name_for_catalog = str(debug_profile.get("build", ""))
    if debug_profile.get("kind") == "integration":
        try:
            discovered_count = catalog.discover(
                common.REPO_ROOT, str(debug_profile.get("run", {}).get("test_profile", "active"))
            ).discovered_count
        except catalog.CatalogError as error:
            print(f"debug: test catalog discovery failed: {error}")
            return 1
    try:
        run_spec, run_overrides = resolve_run_spec(profile, debug_profile, argument, discovered_count)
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
        common.REPO_ROOT / "output" / "scaffold-results" / "build" / build_identity / "result.json"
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
    argument.result_path = result_dir
    evidence_dir = common.REPO_ROOT / "output" / "scaffold-runs" / run_id
    log_path = result_dir / "debug.log"
    backend = debug_profile.get("backend")
    if not isinstance(backend, str):
        print("debug: profile backend is missing")
        return 1
    command: list[str] = []
    private_esp = result_dir / "esp"
    environment = common.controlled_environment()
    if build_identity is not None:
        environment["SCAFFOLD_BUILD_IDENTITY"] = build_identity
    profile_environment = debug_profile.get("environment", {})
    if isinstance(profile_environment, dict):
        environment.update({str(key): str(value) for key, value in profile_environment.items()})
    if isinstance(run_spec, dict):
        environment.update({
            "ZERO_QEMU_TEST_PROFILE": str(run_spec["test_profile"]),
            "ZERO_TEST_ITERATIONS": str(run_spec["iterations"]),
            "ZERO_TEST_SEED": str(run_spec["seed"]),
            "ZERO_TEST_INJECT": ",".join(run_spec["inject"]),
            "ZERO_QEMU_EXPECTED_TEST_COUNT": str(run_spec["discovered_test_count"]),
            "ZERO_QEMU_ACCEL": str(run_spec["qemu_accel"]),
            "ZERO_QEMU_CPU": str(run_spec["qemu_cpu"]),
            "ZERO_QEMU_SMP": str(run_spec["qemu_smp"]),
            "ZERO_QEMU_TIMEOUT": str(run_spec["qemu_timeout_seconds"]),
            "ZERO_QEMU_EXPECT_FATAL_STOP": "1" if run_spec["oracle_kind"] == "fatal-stop" else "0",
            "ZERO_QEMU_EXPECT_FATAL_UART_BUSY": "1"
                if run_spec["oracle_kind"] == "fatal-uart-busy" else "0",
            "ZERO_QEMU_FATAL_TRIGGER": str(run_spec["fatal_trigger"]),
            "ZERO_QEMU_FATAL_PANIC": str(run_spec["fatal_panic"]),
            "ZERO_QEMU_REQUIRE_FATAL_ACK": "1" if run_spec["require_fatal_ack"] else "0",
            "ZERO_QEMU_EXPECTED_FATAL_TARGETS": str(run_spec["expected_fatal_targets"]),
        })
    run_spec_identity = common.value_identity(run_spec) if isinstance(run_spec, dict) else None
    if run_spec_identity:
        environment["SCAFFOLD_RUN_SPEC_IDENTITY"] = run_spec_identity
        environment["SCAFFOLD_PYTHON_ORACLE"] = "1"
    elif not is_host:
        environment["SCAFFOLD_RUN_SPEC_IDENTITY"] = config.profile_identity(
            "debug", profile)
    if not is_host:
        environment["SCAFFOLD_ATTEMPT_UUID"] = str(uuid.uuid4())
    prepare_manifest = None
    is_integration = debug_profile.get("kind") == "integration"
    if is_integration and isinstance(run_spec, dict):
        if build_result_path is None or not build_result_path.is_file():
            print("debug: integration staging requires a matching BuildResult")
            return 1
        build_result = json_load(build_result_path)
        build_catalog = build_result.get("test_catalog")
        catalog_profile = str(run_spec["test_profile"])
        if not isinstance(build_catalog, dict) or catalog_profile not in build_catalog:
            print(f"debug: BuildResult lacks test catalog for profile {catalog_profile}")
            return 1
        catalog_entry = build_catalog[catalog_profile]
        if not isinstance(catalog_entry, dict) or not isinstance(catalog_entry.get("discovered_count"), int):
            print(f"debug: BuildResult test catalog for {catalog_profile} is invalid")
            return 1
        if int(catalog_entry["discovered_count"]) != int(run_spec["discovered_test_count"]):
            print(f"debug: source/catalog test count mismatch for {catalog_profile}")
            return 1
        run_spec["discovered_test_catalog_identity"] = catalog_entry.get("identity")
        payload = _artifact_path(build_result, "runtime-payload")
        efi = _artifact_path(build_result, "efi")
        symbols = _artifact_path(build_result, "symbols")
        if payload is None or efi is None or symbols is None:
            print("debug: BuildResult lacks required integration artifact roles")
            return 1
        esp_boot = private_esp / "efi" / "boot"
        esp_zero = private_esp / "efi" / "zero"
        esp_boot.mkdir(parents=True, exist_ok=False)
        esp_zero.mkdir(parents=True, exist_ok=False)
        shutil.copyfile(efi, esp_boot / "bootx64.efi")
        shutil.copyfile(payload, esp_zero / "ring3.bin")
        prepare_manifest = esp_zero / "test.mf"
        try:
            integration_manifest.write(
                prepare_manifest, payload, int(run_spec["iterations"]), int(run_spec["seed"]),
                tuple(run_spec["inject"]), str(run_spec["test_profile"]),
                "hang-on-fault" if launch_gdb else "exit",
            )
        except (OSError, ValueError) as error:
            print(f"debug: RunSpec manifest preparation failed: {error}")
            return 1
        ovmf_path = str(debug_profile["ovmf_path"])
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
        environment["ZERO_SYMBOL_PATH"] = str(symbols)
        environment["ZERO_LAUNCH_GDB_ON_FAULT"] = "1" if launch_gdb else "0"
        command = ["internal", backend]
    elif backend == "production-efi-ready":
        if build_result_path is None or not build_result_path.is_file():
            print("debug: production staging requires a matching BuildResult")
            return 1
        build_result = json_load(build_result_path)
        efi = _artifact_path(build_result, "efi")
        symbols = _artifact_path(build_result, "symbols")
        if efi is None or symbols is None:
            print("debug: BuildResult lacks required production artifact roles")
            return 1
        ovmf_path = str(debug_profile["ovmf_path"])
        ovmf = common.REPO_ROOT / ovmf_path
        if not ovmf.is_file():
            print(f"debug: OVMF artifact is missing: {ovmf_path}")
            return 1
        command = ["internal", backend]
        environment["ZERO_SYMBOL_PATH"] = str(symbols)
        artifact_set = [
            {"role": item["role"], "sha256": item["sha256"], "bytes": item["bytes"]}
            for item in build_result["artifacts"]
        ]
        environment["SCAFFOLD_ARTIFACT_SET_IDENTITY"] = common.value_identity(
            sorted(artifact_set, key=lambda item: str(item["role"])))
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
    for key, option in (("test_compiler", "--test-compiler"), ("test_mode", "--test-mode")):
        if key in profile_overrides:
            rerun_argv.extend((option, str(profile_overrides[key])))
    image_result_argument = getattr(argument, "image_result", None)
    if image_result_argument is not None:
        rerun_argv.extend(("--image-result", str(image_result_argument)))
    if launch_gdb:
        rerun_argv.append("--launch-gdb-on-fault")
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
        "profile_overrides": profile_overrides,
        "artifact_set_identity": environment.get("SCAFFOLD_ARTIFACT_SET_IDENTITY"),
        "image_result": environment.get("SCAFFOLD_IMAGE_RESULT"),
        "prepared_manifest": str(prepare_manifest.relative_to(common.REPO_ROOT)) if prepare_manifest else None,
        "launch_gdb_on_fault": launch_gdb,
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
        command_result = _run_backend(
            backend, debug_profile, run_spec, command, log_path, output_mode,
            environment, private_esp, efi if "efi" in locals() else None,
            symbols if "symbols" in locals() else None,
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
        launch_target = command[0] if command else backend
        print(f"debug: could not launch {launch_target}: {error}")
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
    try:
        condition_results = conditions.evaluate(
            debug_profile.get("conditions"),
            log_path=log_path,
            run_spec=run_spec,
            receipt_path=receipt_dir / "runner-receipt.txt",
            decoded_dump=capture.get("dump") if isinstance(capture, dict) else None,
        )
    except conditions.ConditionError as error:
        condition_results = [{
            "condition_id": "conditions",
            "status": "ERROR",
            "source": "condition-registry",
            "parser": "none",
            "required": True,
            "observed": {},
            "expected": "valid conditions",
            "failure_reason": str(error),
        }]
    preserved = (evidence_dir / "preservation-complete").is_file()
    runner_timed_out = bool(capture and capture["runner_timed_out"])
    diagnostic_tainted = _diagnostic_tainted(capture)
    identity_error = command_result.exit_code == 0 and capture is None and not is_host
    condition_error = any(item["status"] in ("ERROR", "SKIP") and item.get("required", True) for item in condition_results)
    condition_failure = any(item["status"] == "FAIL" for item in condition_results)
    status = (
        "ERROR" if identity_error
        or condition_error
        else "TIMEOUT" if command_result.timed_out or runner_timed_out
        else "FAIL" if condition_failure or diagnostic_tainted
        else "PASS" if command_result.exit_code == 0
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
        conditions=condition_results,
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
    if status != "PASS" and preserved:
        print(f"decode: ./scaffold decode-dump {evidence_dir.relative_to(common.REPO_ROOT)}/serial.log")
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


def _diagnostic_tainted(capture: dict[str, object] | None) -> bool:
    """A run that published durable diagnostic intent can never be guest PASS.

    Profiles that explicitly declare a diagnostic no-pass expected outcome are
    exempt: their Host Gate PASS proves the negative path is bounded, while the
    receipt still records `diagnostic_verdict=no-pass`.
    """
    if not isinstance(capture, dict):
        return False
    expected_no_pass = isinstance(capture.get("runner_receipt"), dict) \
        and capture["runner_receipt"].get("expected_outcome") in DIAGNOSTIC_NO_PASS_OUTCOMES
    if expected_no_pass:
        return False
    return isinstance(capture.get("diagnostic_intent"), dict) \
        and capture["diagnostic_intent"].get("status") == "issued"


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
