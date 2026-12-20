from __future__ import annotations

import os
import secrets
import shutil
import subprocess
import argparse
import uuid
import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from capture import DIAGNOSTIC_NO_PASS_OUTCOMES, capture_evidence
import common
import config
import build
import build_output
import image as image_builder
import integration_manifest
import integration_runner
import production_runner
import host_tests
import catalog
import conditions

if TYPE_CHECKING:
    import prepared_input
    import prepare_transaction


DEBUG_ENV_KEYS = (
    "BUILD_MODE", "CC", "OVMF_PATH", "ROOT_IMAGE_PROFILE",
    "SCAFFOLD_ATTEMPT_UUID", "SCAFFOLD_BUILD_IDENTITY",
    "ZERO_QEMU_ACCEL", "ZERO_QEMU_CPU", "ZERO_QEMU_SMP", "ZERO_QEMU_TIMEOUT",
    "ZERO_QEMU_DIAGNOSTIC_DEADLINE",
    "ZERO_TEST_SEED", "ZERO_TEST_ITERATIONS", "ZERO_TEST_INJECT",
    "ZERO_QEMU_TEST_PROFILE", "ZERO_QEMU_TERMINAL_POLICY", "ZERO_QEMU_EXPECTED_TEST_COUNT",
    "ZERO_QEMU_EXPECT_FATAL_UART_BUSY",
    "ZERO_PRODUCTION_ADAPTER_REGRESSION", "ZERO_PRODUCTION_REQUIRE_DMAR_TOPOLOGY",
    "ZERO_PRODUCTION_REQUIRE_VTD_DENY_ALL", "ZERO_PRODUCTION_EXTERNAL_ROOT", "ZERO_PRODUCTION_EXPECT",
)

AUTO_PREPARE_PROFILES = {
    "qemu-integration-auto-prepare": ("ensure", "allow-https"),
    "qemu-integration-auto-prepare-offline": ("reuse", "deny"),
}


class PrepareResultPublicationError(RuntimeError):
    pass


class AutoPrepareHandoffError(RuntimeError):
    def __init__(
        self,
        result: prepare_transaction.PrepareResult,
        message: str = "Auto Prepare handoff failed after durable result publication",
    ) -> None:
        super().__init__(message)
        self.result = result


class _AutoPreparedInputOwner:
    def __init__(self) -> None:
        self._prepared: prepared_input.PreparedInput | None = None

    def adopt(self, prepared: prepared_input.PreparedInput) -> None:
        if self._prepared is not None:
            raise RuntimeError("Auto Prepare input ownership is already established")
        self._prepared = prepared

    def close(self, *, primary_terminal: bool) -> BaseException | None:
        prepared = self._prepared
        self._prepared = None
        if prepared is None:
            return None
        try:
            prepared.close()
        except BaseException as error:
            if not primary_terminal:
                raise
            return error
        return None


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
        "--network-policy", choices=("allow-https", "deny"), default=None,
    )
    debug_parser.add_argument(
        "--add-source", action="append", default=[], metavar="RESOURCE=LOCATOR",
    )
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


def append_prepare_overrides(argv: list[str], argument: argparse.Namespace) -> None:
    network_policy = getattr(argument, "network_policy", None)
    if network_policy is not None:
        argv.extend(("--network-policy", str(network_policy)))
    for source in getattr(argument, "add_source", []):
        argv.extend(("--add-source", str(source)))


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
    firmware_input: prepared_input.PreparedInput | None = None,
) -> common.CommandResult:
    if backend == "integration-qemu":
        if run_spec is None or efi is None or symbols is None:
            raise OSError("integration backend requires a RunSpec, EFI, and symbols artifact")
        return integration_runner.run_internal(
            qemu_path=str(profile["qemu_path"]),
            ovmf=None if firmware_input is not None
            else common.REPO_ROOT / str(profile["ovmf_path"]),
            prepared_firmware=firmware_input,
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
            ovmf=None if firmware_input is not None
            else common.REPO_ROOT / str(profile["ovmf_path"]),
            prepared_firmware=firmware_input,
            efi=efi,
            expected_hash=common.sha256_file(efi),
            profile=str(environment.get("ROOT_IMAGE_PROFILE", "generic")),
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


def _resolve_auto_prepare_plan(
    profile: str, debug_profile: dict[str, object],
    network_policy_override: str | None = None,
    add_sources: list[str] | None = None,
) -> prepare_transaction.ResolvedPreparePlan | None:
    add_sources = add_sources or []
    if (network_policy_override is not None or add_sources) \
            and profile != "qemu-integration-auto-prepare":
        raise config.ConfigError(
            f"debug profile {profile} does not accept Prepare overrides"
        )
    fixed_policy = AUTO_PREPARE_PROFILES.get(profile)
    if fixed_policy is None:
        return None
    import prepare_transaction

    inputs = debug_profile.get("execution_inputs")
    firmware = inputs.get("firmware") if isinstance(inputs, dict) else None
    if not isinstance(firmware, dict) or firmware != {
        "input_owner": "prepared-resource",
        "resource": "ovmf",
        "consumer_role": "qemu-pflash-code",
    }:
        raise config.ConfigError(f"debug.{profile} has invalid fixed prepared binding")
    if (debug_profile.get("prepare_policy"), debug_profile.get("network_policy")) != fixed_policy:
        raise config.ConfigError(f"debug.{profile} has invalid fixed Prepare policy")
    resource = config.prepare_resources().get("ovmf")
    if resource is None:
        raise config.ConfigError("Prepare resource ovmf is missing")
    local_sources: list[str] = []
    for value in add_sources:
        selected, separator, locator = value.partition("=")
        if not separator or selected != "ovmf" or not locator:
            raise config.ConfigError(
                "--add-source must use ovmf=<project:...|file:///...>"
            )
        local_sources.append(locator)
    network_policy = network_policy_override or fixed_policy[1]
    return prepare_transaction.resolve_prepare_plan(
        resource,
        local_sources,
        prepare_policy=fixed_policy[0],
        network_policy=network_policy,
        consumer=prepare_transaction.ConsumerContext(
            "auto-debug", profile=profile, slot="firmware", resource="ovmf",
        ),
    )


def _execute_auto_prepare(
    plan: prepare_transaction.ResolvedPreparePlan,
    result_dir: Path,
) -> tuple[prepare_transaction.PrepareResult, prepared_input.PreparedInput | None]:
    import prepared_input
    import prepare_store
    import prepare_transaction

    store = prepare_store.PrepareStore(common.REPO_ROOT)
    published_result: prepare_transaction.PrepareResult | None = None
    try:
        project_fd = os.open(
            common.REPO_ROOT,
            os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
        )
    except OSError as error:
        raise prepare_store.PrepareStoreInvalid(
            "project root is unavailable before Auto Prepare execution",
        ) from error
    try:
        try:
            project_metadata = os.fstat(project_fd)
            if (project_metadata.st_dev, project_metadata.st_ino) != store.repository_anchor:
                raise prepare_store.PrepareStoreInvalid(
                    "project root changed before Auto Prepare execution",
                )

            def publish(
                resolved: prepare_transaction.ResolvedPreparePlan,
                result: prepare_transaction.PrepareResult,
            ) -> None:
                nonlocal published_result
                try:
                    for name, record in (
                        ("plan.json", resolved.record),
                        ("result.json", result.record),
                        ("diagnostics.json", result.diagnostics.record),
                    ):
                        _write_prepare_record(
                            result_dir / name, record, prepare_transaction,
                        )
                    read_plan = prepare_transaction.parse_plan_record(
                        _read_prepare_record(result_dir / "plan.json", prepare_transaction),
                    )
                    read_result = prepare_transaction.parse_result_record(
                        _read_prepare_record(result_dir / "result.json", prepare_transaction),
                        read_plan,
                    )
                    read_diagnostics = prepare_transaction.parse_diagnostics(
                        _read_prepare_record(
                            result_dir / "diagnostics.json", prepare_transaction,
                        ),
                        read_plan,
                    )
                    prepare_transaction.validate_result_diagnostics_pair(
                        read_result, read_diagnostics, read_plan,
                    )
                except BaseException as error:
                    raise PrepareResultPublicationError(
                        "Auto Prepare result record publication failed",
                    ) from error
                published_result = result

            result = prepare_transaction.execute_prepare_plan(
                plan, store, project_root_fd=project_fd, result_publisher=publish,
            )
        finally:
            os.close(project_fd)
    except BaseException as error:
        if published_result is not None:
            raise AutoPrepareHandoffError(published_result) from error
        raise
    if published_result is not result:
        if published_result is not None:
            raise AutoPrepareHandoffError(
                published_result,
                "Auto Prepare execution returned a different published result",
            )
        raise PrepareResultPublicationError("Auto Prepare result publisher lost the terminal result")
    if not result.consumer_allowed:
        return result, None

    resource = store.reuse_resource(plan.resource_spec.name, result.resource_identity)
    prepared: prepared_input.PreparedInput | None = None
    try:
        with resource.lock(exclusive=False):
            source_fd = resource.open_object_locked()
            try:
                prepared = prepared_input.prepare_file_v1(
                    source_fd, plan.resource_spec.identity,
                    memfd_name=f"zero-debug-{plan.consumer.profile}-firmware",
                )
            finally:
                try:
                    os.close(source_fd)
                except OSError as error:
                    raise prepare_store.PrepareUnlockError(
                        "CAS source descriptor close failed",
                    ) from error
        if prepared is None:
            raise prepared_input.PreparedInputError(
                "Auto Prepare did not create a typed input",
            )
        return result, prepared
    except BaseException as error:
        if prepared is not None:
            try:
                prepared.close()
            except prepared_input.PreparedInputError:
                # Preserve the already classified close/unlock terminal.
                pass
        raise AutoPrepareHandoffError(result) from error


def _write_prepare_record(
    path: Path,
    value: object,
    transaction_module: Any,
) -> None:
    encoded = transaction_module.canonical_record_bytes(value)
    temporary = path.with_name(f".{path.name}.{os.getpid()}.tmp")
    with temporary.open("wb") as stream:
        stream.write(encoded)
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)
    common.fsync_directory(path.parent)


def _read_prepare_record(path: Path, transaction_module: Any) -> object:
    with path.open("rb") as stream:
        encoded = stream.read(transaction_module.MAX_RECORD_BYTES + 1)
    if len(encoded) > transaction_module.MAX_RECORD_BYTES:
        raise transaction_module.PrepareTransactionError(
            "Prepare record exceeds 16384 bytes",
        )
    return transaction_module.parse_canonical_record(encoded)


def _prepared_input_edge(
    profile: str,
    plan: prepare_transaction.ResolvedPreparePlan,
    result: prepare_transaction.PrepareResult,
    preparation_record_identity: str,
    capture: dict[str, object] | None,
) -> dict[str, object] | None:
    receipt = capture.get("runner_receipt") if isinstance(capture, dict) else None
    if not isinstance(receipt, dict):
        return None
    qemu_argv_identity = receipt.get("qemu_argv_identity")
    if receipt.get("firmware_owner") != "prepared-resource" \
            or receipt.get("firmware_identity") != result.resource_identity \
            or receipt.get("firmware_preparation_identity") != preparation_record_identity \
            or not isinstance(qemu_argv_identity, str) \
            or len(qemu_argv_identity) != 64 \
            or any(character not in "0123456789abcdef" for character in qemu_argv_identity):
        return None
    return {
        "input_owner": "AUTO_DEBUG",
        "consumer_key": profile,
        "slot": "firmware",
        "resource_name": plan.resource_spec.name,
        "resource_identity": result.resource_identity,
        "prepare_policy": plan.prepare_policy,
        "network_policy": plan.network_policy,
        "prepare_result_identity": result.identity,
        "preparation_record_identity": preparation_record_identity,
        "qemu_argv_identity": qemu_argv_identity,
    }


def _firmware_evidence(
    firmware_input: prepared_input.PreparedInput,
    capture: dict[str, object] | None,
) -> dict[str, str] | None:
    receipt = capture.get("runner_receipt") if isinstance(capture, dict) else None
    if not isinstance(receipt, dict):
        return None
    qemu_identity = receipt.get("qemu_argv_identity")
    if receipt.get("firmware_owner") != "prepared-resource" \
            or receipt.get("firmware_identity") != firmware_input.resource_identity.encode() \
            or receipt.get("firmware_preparation_identity") != firmware_input.record_identity \
            or not isinstance(qemu_identity, str) \
            or len(qemu_identity) != 64 \
            or any(character not in "0123456789abcdef" for character in qemu_identity):
        return None
    return {
        "preparation_record_identity": firmware_input.record_identity,
        "qemu_argv_identity": qemu_identity,
    }


def run(
    argument: argparse.Namespace,
    *,
    release_firmware: prepared_input.PreparedInput | None = None,
    release_execution_inputs: dict[str, object] | None = None,
) -> int:
    auto_input_owner = _AutoPreparedInputOwner()
    try:
        status = _run(
            argument,
            release_firmware=release_firmware,
            release_execution_inputs=release_execution_inputs,
            auto_input_owner=auto_input_owner,
        )
    except BaseException:
        auto_input_owner.close(primary_terminal=True)
        raise
    auto_input_owner.close(primary_terminal=status != 0)
    return status


def _run(
    argument: argparse.Namespace,
    *,
    release_firmware: prepared_input.PreparedInput | None = None,
    release_execution_inputs: dict[str, object] | None = None,
    auto_input_owner: _AutoPreparedInputOwner,
) -> int:
    profile = argument.profile
    output_mode = getattr(argument, "output", "live")
    argument.firmware_evidence = None
    if release_firmware is not None:
        try:
            import prepared_input
        except ImportError as error:
            print(f"debug: prepared input effect module is unavailable: {error}")
            return 1
        if not isinstance(release_firmware, prepared_input.PreparedInput):
            print("debug: Release firmware input is not a PreparedInput")
            return 1

    try:
        debug_profile = config.debug_profile(profile)
    except config.ConfigError as error:
        print(f"debug: {error}")
        return 1
    if (getattr(argument, "network_policy", None) is not None
            or getattr(argument, "add_source", [])) \
            and profile != "qemu-integration-auto-prepare":
        print(f"debug: profile {profile} does not accept Prepare overrides")
        return 1
    if release_firmware is not None:
        try:
            bindings = config.prepare_model.validate_execution_inputs(
                release_execution_inputs, config.prepare_resources(),
                allow_release_readonly=True,
            )
        except config.prepare_model.PrepareModelError as error:
            print(f"debug: invalid Release execution inputs: {error}")
            return 1
        firmware_binding = bindings.get("firmware")
        if set(bindings) != {"firmware"} or not isinstance(
            firmware_binding,
            config.prepare_model.ReleaseReadonlyPreparedResourceInput,
        ):
            print("debug: Release execution inputs do not contain the closed firmware slot")
            return 1
        debug_profile["execution_inputs"] = {
            "firmware": dict(vars(firmware_binding)),
        }
        debug_profile.pop("ovmf_path", None)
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
    build_namespace = build.namespace_for(build_name, compiler, build_mode) if build_name else None
    build_result_path = (
        common.REPO_ROOT / "output" / "scaffold-results" / "build" / build_identity / "result.json"
        if build_identity else None
    )
    run_id = common.new_run_id("debug")
    result_dir = common.make_result_dir("debug", run_id)
    argument.result_path = result_dir
    evidence_dir = common.REPO_ROOT / "output" / "scaffold-runs" / run_id
    log_path = result_dir / "debug.log"
    backend = debug_profile.get("backend")
    if not isinstance(backend, str):
        print("debug: profile backend is missing")
        return 1
    manifest: dict[str, object] = {
        "schema": "scaffold.debug.v1",
        "run_id": run_id,
        "transaction": "debug",
        "profile": profile,
        "build_profile": build_name,
        "build_policy": build_policy,
        "status": "RUNNING",
        "started_at": common.utc_now(),
        "repository": common.git_identity(),
    }
    if profile in AUTO_PREPARE_PROFILES:
        manifest.update(prepare_terminal=None, prepared_input_edge=None)
    common.write_json(result_dir / "manifest.json", manifest)
    try:
        auto_prepare_plan = _resolve_auto_prepare_plan(
            profile, debug_profile,
            getattr(argument, "network_policy", None),
            getattr(argument, "add_source", []),
        )
    except (config.ConfigError, ImportError, ValueError) as error:
        manifest.update(status="ERROR", finished_at=common.utc_now(), prepare_error=str(error))
        if profile in AUTO_PREPARE_PROFILES and isinstance(error, ImportError):
            manifest["prepare_terminal"] = {
                "kind": "NOT_STARTED",
                "plan_identity": None,
                "result_identity": None,
                "reason": "REJECTED",
                "cas_postcondition": "UNOBSERVED",
            }
        common.write_json(result_dir / "manifest.json", manifest)
        print(f"debug: {error}")
        return 1
    if release_firmware is not None:
        if debug_profile.get("kind") == "host":
            print("debug: host profile cannot consume Release firmware")
            return 1
        if auto_prepare_plan is not None:
            print("debug: Release firmware cannot use an Auto Prepare profile")
            return 1
    try:
        reusable = bool(
            build_result_path and build_result_path.is_file()
            and build_namespace is not None
            and _build_result_is_reusable(
                build_result_path, build_name, str(build_identity), build_namespace,
            )
        )
    except build_output.BuildOutputError as error:
        if build_policy != "ensure":
            manifest.update(
                status="ERROR", finished_at=common.utc_now(),
                build_output_error=str(error),
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print(f"debug: {error}")
            common.print_result_path(result_dir)
            return 1
        reusable = False
    if build_name:
        if build_policy == "reuse" and not reusable:
            manifest.update(
                status="ERROR", finished_at=common.utc_now(),
                build_error=f"no reusable BuildResult for {build_name}",
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print(f"debug: no reusable BuildResult for {build_name}")
            return 1
        if build_policy == "ensure" and not reusable:
            status = build.run(argparse.Namespace(
                profile=build_name, cc=compiler, mode=build_mode, f=False, output=output_mode,
            ))
            if status != 0:
                manifest.update(
                    status="ERROR", finished_at=common.utc_now(), build_exit_code=status,
                )
                common.write_json(result_dir / "manifest.json", manifest)
                return status

    command: list[str] = []
    private_esp = result_dir / "esp"
    build_result = None
    if build_result_path is not None and build_namespace is not None:
        required_roles = (
            ("runtime-payload", "efi", "symbols")
            if debug_profile.get("kind") == "integration"
            else (("efi", "symbols", "root-bundle")
                  if any(item.get("role") == "root-bundle"
                         for item in config.build_profile(build_name).get("artifacts", []))
                  else ("efi", "symbols"))
        )
        try:
            build_result = build_output.snapshot_build_result(
                build_namespace,
                build_result_path,
                profile=build_name,
                build_identity=str(build_identity),
                required_roles=required_roles,
                snapshot_root=result_dir / "build-inputs",
            )
        except build_output.BuildOutputError as error:
            manifest.update(
                status="ERROR", finished_at=common.utc_now(),
                build_output_error=str(error),
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print(f"debug: {error}")
            common.print_result_path(result_dir)
            return 1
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
        assert isinstance(build_result, dict)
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
        artifact_set = [
            {"role": artifact["role"], "sha256": artifact["sha256"], "bytes": artifact["bytes"]}
            for artifact in build_result["artifacts"]
        ]
        artifact_set.append(dict(common.file_identity(prepare_manifest), role="runtime-manifest"))
        if auto_prepare_plan is None and release_firmware is None:
            ovmf_path = str(debug_profile["ovmf_path"])
            ovmf = common.REPO_ROOT / ovmf_path
            if not ovmf.is_file():
                print(f"debug: OVMF artifact is missing: {ovmf_path}")
                return 1
            artifact_set.append(dict(common.file_identity(ovmf), role="ovmf"))
        else:
            resource_identity = auto_prepare_plan.resource_spec.identity \
                if auto_prepare_plan is not None else release_firmware.resource_identity
            artifact_set.append({
                "role": "ovmf",
                "sha256": resource_identity.sha256,
                "bytes": resource_identity.size,
            })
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
        assert isinstance(build_result, dict)
        efi = _artifact_path(build_result, "efi")
        symbols = _artifact_path(build_result, "symbols")
        if efi is None or symbols is None:
            print("debug: BuildResult lacks required production artifact roles")
            return 1
        if release_firmware is None:
            ovmf_path = str(debug_profile["ovmf_path"])
            ovmf = common.REPO_ROOT / ovmf_path
            if not ovmf.is_file():
                print(f"debug: OVMF artifact is missing: {ovmf_path}")
                return 1
        command = ["internal", backend]
        bundle = _artifact_path(build_result, "root-bundle")
        fixture = environment.get("ZERO_PRODUCTION_ROOT_BUNDLE_FIXTURE")
        fixture_identity = None
        if fixture:
            try:
                if bundle is None:
                    raise ValueError("root bundle fixture requires a snapshotted source artifact")
                bundle = production_runner.prepare_root_bundle_fixture(
                    fixture, bundle, result_dir / "root-bundle-fixture", compiler)
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                manifest.update(status="ERROR", finished_at=common.utc_now(), fixture_error=str(error))
                common.write_json(result_dir / "manifest.json", manifest)
                print(f"debug: root bundle fixture failed: {error}")
                return 1
            fixture_identity = {"kind": fixture, "present": bundle is not None,
                                "path": str(bundle.relative_to(common.REPO_ROOT)) if bundle else None,
                                "sha256": common.sha256_file(bundle) if bundle else None,
                                "bytes": bundle.stat().st_size if bundle else 0}
            manifest["root_bundle_input"] = fixture_identity
        if bundle is not None:
            environment["ZERO_PRODUCTION_ROOT_BUNDLE"] = str(bundle)
            environment["ZERO_PRODUCTION_ROOT_BUNDLE_SHA256"] = common.sha256_file(bundle)
        environment["ZERO_SYMBOL_PATH"] = str(symbols)
        artifact_set = [
            {"role": item["role"], "sha256": item["sha256"], "bytes": item["bytes"]}
            for item in build_result["artifacts"]
        ]
        if fixture:
            artifact_set = [item for item in artifact_set if item["role"] != "root-bundle"]
            if bundle is not None:
                artifact_set.append({"role": "root-bundle", "sha256": common.sha256_file(bundle),
                                     "bytes": bundle.stat().st_size})
        environment["SCAFFOLD_ARTIFACT_SET_IDENTITY"] = common.value_identity(
            sorted(artifact_set, key=lambda item: str(item["role"])))
    firmware_input = release_firmware
    preparation_record_identity: str | None = None
    prepare_result: prepare_transaction.PrepareResult | None = None
    if auto_prepare_plan is not None:
        try:
            import prepared_input
            import prepare_store
            import prepare_transaction
        except ImportError as error:
            manifest.update(
                status="ERROR", finished_at=common.utc_now(), prepare_error=str(error),
                prepare_terminal={
                    "kind": "NOT_STARTED",
                    "plan_identity": auto_prepare_plan.identity,
                    "result_identity": None,
                    "reason": "REJECTED",
                    "cas_postcondition": "UNOBSERVED",
                },
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print(f"debug: Auto Prepare effect modules are unavailable: {error}")
            return 1
        try:
            prepare_result, firmware_input = _execute_auto_prepare(auto_prepare_plan, result_dir)
            if firmware_input is not None:
                try:
                    auto_input_owner.adopt(firmware_input)
                except BaseException as error:
                    try:
                        firmware_input.close()
                    except BaseException:
                        pass
                    raise AutoPrepareHandoffError(prepare_result) from error
        except (KeyboardInterrupt, prepare_transaction.PrepareInterrupted) as error:
            prepare_interrupt = error if isinstance(
                error, prepare_transaction.PrepareInterrupted,
            ) else error.__context__
            reason = prepare_interrupt.reason if isinstance(
                prepare_interrupt, prepare_transaction.PrepareInterrupted,
            ) else "HOST_TERMINATION" if isinstance(
                error, common.HostTerminationInterrupt,
            ) else "USER_INTERRUPT"
            manifest.update(
                status="INTERRUPTED", finished_at=common.utc_now(),
                initial_signal="host-signal", prepare_error=str(error),
                prepare_terminal=_auto_prepare_terminal(
                    "INTERRUPTED", auto_prepare_plan, reason,
                    "REVALIDATION_REQUIRED",
                ),
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print("debug: Auto Prepare interrupted")
            common.print_result_path(result_dir)
            return 130
        except AutoPrepareHandoffError as error:
            prepare_result = error.result
            cause = error.__cause__ or error
            manifest.update(
                status="ERROR", finished_at=common.utc_now(),
                prepare_terminal={
                    "kind": "RESULT",
                    "plan_identity": auto_prepare_plan.identity,
                    "result_identity": prepare_result.identity,
                    "reason": None,
                    "cas_postcondition": prepare_result.cas_postcondition,
                },
                prepare_handoff_error={
                    "type": type(cause).__name__,
                    "message": str(cause),
                },
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print(f"debug: Auto Prepare handoff failed: {cause}")
            common.print_result_path(result_dir)
            return 1
        except prepare_store.PrepareStoreInitError as error:
            return _finish_auto_prepare_error(
                manifest, result_dir, auto_prepare_plan, error,
                "NOT_STARTED", "STORE_INIT_FAILED", "UNOBSERVED",
            )
        except prepare_store.PrepareLockUnavailable as error:
            return _finish_auto_prepare_error(
                manifest, result_dir, auto_prepare_plan, error,
                "NOT_STARTED", "LOCK_UNAVAILABLE", "UNOBSERVED",
            )
        except prepare_store.PrepareStoreInvalid as error:
            return _finish_auto_prepare_error(
                manifest, result_dir, auto_prepare_plan, error,
                "NOT_STARTED", "STORE_INVALID", "UNOBSERVED",
            )
        except PrepareResultPublicationError as error:
            return _finish_auto_prepare_error(
                manifest, result_dir, auto_prepare_plan, error,
                "RESULT_ERROR", "RESULT_PUBLICATION_FAILED",
                "REVALIDATION_REQUIRED",
            )
        except prepare_store.PrepareStagingCleanupError as error:
            return _finish_auto_prepare_error(
                manifest, result_dir, auto_prepare_plan, error,
                "RESULT_ERROR", "STAGING_CLEANUP_FAILED",
                "REVALIDATION_REQUIRED",
            )
        except prepare_transaction.PrepareInterruptQuiesceError as error:
            return _finish_auto_prepare_error(
                manifest, result_dir, auto_prepare_plan, error,
                "RESULT_ERROR", "INTERRUPT_QUIESCE_FAILED",
                "REVALIDATION_REQUIRED",
            )
        except prepare_store.PrepareUnlockError as error:
            return _finish_auto_prepare_error(
                manifest, result_dir, auto_prepare_plan, error,
                "RESULT_ERROR", "UNLOCK_FAILED", "REVALIDATION_REQUIRED",
            )
        except (OSError, RuntimeError, prepare_store.PrepareStoreError,
                prepare_transaction.PrepareTransactionError,
                prepared_input.PreparedInputError) as error:
            manifest.update(
                status="ERROR", finished_at=common.utc_now(), prepare_error=str(error),
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print(f"debug: Auto Prepare failed without a closed terminal: {error}")
            common.print_result_path(result_dir)
            return 1
        manifest["prepare_terminal"] = {
            "kind": "RESULT",
            "plan_identity": auto_prepare_plan.identity,
            "result_identity": prepare_result.identity,
            "reason": None,
            "cas_postcondition": prepare_result.cas_postcondition,
        }
        common.write_json(result_dir / "manifest.json", manifest)
        if firmware_input is None:
            manifest.update(
                status="ERROR", finished_at=common.utc_now(),
                prepare_error=f"Auto Prepare ended with {prepare_result.resolution}",
            )
            common.write_json(result_dir / "manifest.json", manifest)
            print(f"debug: Auto Prepare {prepare_result.resolution}")
            common.print_result_path(result_dir)
            return 1
        preparation_record_identity = firmware_input.record_identity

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
    append_prepare_overrides(rerun_argv, argument)
    for key, option in (("test_compiler", "--test-compiler"), ("test_mode", "--test-mode")):
        if key in profile_overrides:
            rerun_argv.extend((option, str(profile_overrides[key])))
    image_result_argument = getattr(argument, "image_result", None)
    if image_result_argument is not None:
        rerun_argv.extend(("--image-result", str(image_result_argument)))
    if launch_gdb:
        rerun_argv.append("--launch-gdb-on-fault")
    manifest.update({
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
        "build_snapshot": build_result.get("build_snapshot")
        if isinstance(build_result, dict) else None,
        "image_result": environment.get("SCAFFOLD_IMAGE_RESULT"),
        "prepared_manifest": str(prepare_manifest.relative_to(common.REPO_ROOT)) if prepare_manifest else None,
        "launch_gdb_on_fault": launch_gdb,
        "timeout_seconds": debug_profile["timeout_seconds"],
        "status": "RUNNING",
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
    })
    common.write_json(result_dir / "manifest.json", manifest)
    override_summary = "" if not run_overrides else " overrides=" + ",".join(
        f"{key}={value}" for key, value in run_overrides.items()
    )
    print(f"debug {profile}: starting{override_summary}", flush=True)
    prepared_input_cleanup_error: BaseException | None = None
    try:
        try:
            command_result = _run_backend(
                backend, debug_profile, run_spec, command, log_path, output_mode,
                environment, private_esp, efi if "efi" in locals() else None,
                symbols if "symbols" in locals() else None, firmware_input,
            )
        except BaseException:
            auto_input_owner.close(primary_terminal=True)
            raise
        else:
            prepared_input_cleanup_error = auto_input_owner.close(
                primary_terminal=True,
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
    except (OSError, RuntimeError) as error:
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
        if prepared_input_cleanup_error is not None:
            manifest["prepared_input_cleanup_error"] = {
                "type": type(prepared_input_cleanup_error).__name__,
                "message": str(prepared_input_cleanup_error),
            }
        common.write_json(result_dir / "manifest.json", manifest)
        print(f"debug: evidence analysis failed: {error}")
        common.print_result_path(result_dir)
        return 1
    auto_edge = None
    if release_firmware is not None:
        argument.firmware_evidence = _firmware_evidence(release_firmware, capture)
    if auto_prepare_plan is not None and prepare_result is not None \
            and preparation_record_identity is not None:
        auto_edge = _prepared_input_edge(
            profile, auto_prepare_plan, prepare_result,
            preparation_record_identity, capture,
        )
        manifest["prepared_input_edge"] = auto_edge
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
    identity_error = command_result.exit_code == 0 and not is_host and (
        capture is None or (auto_prepare_plan is not None and auto_edge is None)
    )
    condition_error = any(item["status"] in ("ERROR", "SKIP") and item.get("required", True) for item in condition_results)
    condition_failure = any(item["status"] == "FAIL" for item in condition_results)
    status = (
        "ERROR" if prepared_input_cleanup_error is not None
        or identity_error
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
        identity_error=(
            "prepared input launch edge unavailable"
            if identity_error and auto_prepare_plan is not None
            else "runner receipt unavailable" if identity_error else None
        ),
        capture=capture,
        conditions=condition_results,
        initial_signal=(
            "timeout" if status == "TIMEOUT"
            else "protocol-error" if status == "ERROR"
            else None if status == "PASS"
            else "condition-failure" if command_result.exit_code == 0 and condition_failure
            else "runner-failure"
        ),
    )
    if prepared_input_cleanup_error is not None:
        manifest["prepared_input_cleanup_error"] = {
            "type": type(prepared_input_cleanup_error).__name__,
            "message": str(prepared_input_cleanup_error),
        }
    common.write_json(result_dir / "manifest.json", manifest)
    if not preserved and private_esp.is_dir():
        shutil.rmtree(private_esp)
    print(f"debug {profile}: {status}")
    if preserved:
        print(f"evidence: {evidence_dir.relative_to(common.REPO_ROOT)}")
    elif capture is not None:
        print("evidence: runner receipt retained; bulk evidence not preserved")
    elif status == "PASS":
        print("evidence: successful temporary run cleaned by retention policy")
    else:
        print("evidence: unavailable (no preserved runner receipt or bulk evidence)")
    if status != "PASS" and preserved:
        print(f"decode: ./scaffold decode-dump {evidence_dir.relative_to(common.REPO_ROOT)}/serial.log")
    common.print_result_path(result_dir)
    return 0 if status == "PASS" else 1


def _auto_prepare_terminal(
    kind: str,
    plan: prepare_transaction.ResolvedPreparePlan,
    reason: str,
    postcondition: str,
) -> dict[str, object]:
    return {
        "kind": kind,
        "plan_identity": plan.identity,
        "result_identity": None,
        "reason": reason,
        "cas_postcondition": postcondition,
    }


def _finish_auto_prepare_error(
    manifest: dict[str, object],
    result_dir: Path,
    plan: prepare_transaction.ResolvedPreparePlan,
    error: BaseException,
    kind: str,
    reason: str,
    postcondition: str,
) -> int:
    manifest.update(
        status="ERROR", finished_at=common.utc_now(), prepare_error=str(error),
        prepare_terminal=_auto_prepare_terminal(kind, plan, reason, postcondition),
    )
    common.write_json(result_dir / "manifest.json", manifest)
    print(f"debug: Auto Prepare failed: {error}")
    common.print_result_path(result_dir)
    return 1


def _build_result_is_reusable(
    path: Path,
    profile: str,
    identity: str,
    namespace: build_output.BuildOutputNamespace,
) -> bool:
    try:
        with build_output.namespace_lock(namespace, exclusive=False):
            result = json_load(path)
            if result.get("status") != "PASS" or result.get("profile") != profile or result.get("build_identity") != identity:
                return False
            if result.get("profile_identity") != config.profile_identity("build", profile):
                return False
            output_namespace = result.get("build_output_namespace")
            if not isinstance(output_namespace, dict) \
                    or output_namespace.get("identity") != namespace.identity \
                    or output_namespace.get("record") != namespace.record:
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
