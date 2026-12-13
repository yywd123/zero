from __future__ import annotations

import json
import os
import argparse
from pathlib import Path
import shlex

import common
import config
import catalog
import artifact_validation
import build_output
from license_compliance import build_source_license_closure


def run_make_target(target: str, variables: dict[str, str], *,
                    output_mode: str, timeout_seconds: float) -> common.CommandResult:
    argv = ["make", *(f"{key}={value}" for key, value in variables.items()), target]
    return common.run_command(argv, output_mode=output_mode,
                              execution_timeout=timeout_seconds)


def _write_makefile(
        path: Path, artifact_manifest: Path, metadata_path: Path, make_target: str,
        artifacts: list[dict[str, object]], validation_ids: list[str],
        ) -> None:
    entries = [
        (str(item["role"]), str(item["path"]).replace("{object_dir}", "$(OBJ_DIR)", 1).replace("{bundle_object_dir}", "$(BUNDLE_OBJ_DIR)", 1))
        for item in artifacts
    ]
    prerequisites = " \\\n\t".join([
        make_target,
        *(artifact_path for _, artifact_path in entries),
        *artifact_validation.prerequisites(validation_ids),
    ])
    temporary_manifest = artifact_manifest.with_name(f".{artifact_manifest.name}.tmp")
    temporary_metadata = metadata_path.with_name(f".{metadata_path.name}.tmp")
    records = " \\\n\t\t".join(shlex.quote(f"{role}={artifact_path}") for role, artifact_path in entries)
    metadata = " \\\n\t\t".join(shlex.quote(item) for item in (
        "object_dir=$(OBJ_DIR)",
        "config_stamp=$(CONFIG_STAMP)",
        "external_root=$(EXTERNAL_ROOT)",
        "kernel_closure=$(OBJ_DIR)/kernel-closure.json",
        "lto_object=$(firstword $(C_OBJS))",
        "source_date_epoch=$(SOURCE_DATE_EPOCH)",
        "objcopy=$(OBJCOPY)",
        "production_init=$(PRODUCTION_INIT_BIN)",
        "production_init_profile=$(PRODUCTION_INIT_PROFILE)",
        "root_fixture_exit_after_ready=$(ROOT_FIXTURE_EXIT_AFTER_READY)",
        "production_smoke_inject_mask=$(PRODUCTION_SMOKE_INJECT_MASK)",
        "vtd_deny_all_activation=$(VTD_DENY_ALL_ACTIVATION)",
        "registry_broker_elf=$(REGISTRY_BROKER_ELF)",
        "smoke_supervisor_elf=$(RING3_SMOKE_SUPERVISOR_ELF)",
        "smoke_supervisor_bin=$(RING3_SMOKE_SUPERVISOR_BIN)",
        "runtime_payload=$(INTEGRATION_RUNTIME_PAYLOAD_BIN)",
        "build_mode=$(BUILD_MODE)",
        "cc=$(CC)",
        "cxx=$(CXX)",
        "symbols=$(OBJ_DIR)/libzero.so",
        "efi=$(OBJ_DIR)/zero.efi",
        "build_source_inputs=$(SCAFFOLD_BUILD_SOURCE_INPUTS)",
        "build_dependency_records=$(SCAFFOLD_BUILD_DEPENDENCY_RECORDS)",
    ))
    content = (
        ".PHONY: scaffold-profile-artifacts\n"
        f"scaffold-profile-artifacts: {prerequisites}\n"
        f"\t@printf '%s\\n' {records} > {shlex.quote(str(temporary_manifest))}\n"
        f"\t@mv {shlex.quote(str(temporary_manifest))} {shlex.quote(str(artifact_manifest))}\n"
        f"\t@printf '%s\\n' {metadata} > {shlex.quote(str(temporary_metadata))}\n"
        f"\t@mv {shlex.quote(str(temporary_metadata))} {shlex.quote(str(metadata_path))}\n"
    )
    temporary = path.with_name(f".{path.name}.tmp")
    temporary.write_text(content, encoding="utf-8")
    temporary.replace(path)


def _read_artifact_manifest(path: Path) -> list[tuple[str, Path]]:
    artifacts: list[tuple[str, Path]] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        role, separator, artifact_path = line.partition("=")
        if not separator or not role or not artifact_path:
            raise ValueError("generated artifact manifest is malformed")
        artifacts.append((role, common.REPO_ROOT / artifact_path))
    return artifacts


def _read_metadata(path: Path) -> dict[str, str]:
    metadata: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        key, separator, value = line.partition("=")
        if not separator or not key:
            raise ValueError("generated build metadata is malformed")
        metadata[key] = value
    return metadata

def register_cli_argparser(subcommands : argparse._SubParsersAction[argparse.ArgumentParser]) -> None:
    build_parser = subcommands.add_parser("build", help="build and verify artifacts")
    build_parser.add_argument("profile", nargs='?', default="production-generic", help="profile to be built")
    build_parser.add_argument("-f", default=False, help="forced rebuild", action="store_true")
    build_parser.add_argument("--mode", choices=("debug", "release"), default="debug", help="build mode")
    build_parser.add_argument("--cc", default="gcc", help="C compiler passed to Make")
    build_parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def _resolved_build(
    profile: str, cc: str, mode: str,
) -> tuple[dict[str, object], str, str, dict[str, str], build_output.BuildOutputNamespace]:
    build_profile = config.build_profile(profile)
    configured_vars = build_profile.get("make_vars", {})
    if not isinstance(configured_vars, dict):
        raise config.ConfigError("make_vars must be a table")
    cc_identity = common.command_identity([cc, "--version"])
    toolchain = "clang" if "clang" in cc_identity.lower() else "gcc"
    make_variables = {
        "ARCH": str(build_profile.get("architecture", "x86_64")),
        "BUILD_MODE": mode,
        "BUILD_PLATFORM": "linux",
        "CC": cc,
        "CXX": "clang++" if toolchain == "clang" else "g++",
        "PRODUCTION_INIT_PROFILE": "generic",
        "ROOT_FIXTURE_EXIT_AFTER_READY": "0",
        "PRODUCTION_SMOKE_INJECT_MASK": "0",
        "PRODUCTION_ADAPTER_INJECT_MASK": "0",
        "QEMU_INTEGRATION_TEST": "0",
        "VTD_DENY_ALL_ACTIVATION": "0",
        "ROOT_TEMPLATE": "0",
    }
    make_variables.update({str(key): str(value) for key, value in configured_vars.items()})
    namespace = build_output.resolve_namespace(make_variables, toolchain)
    make_variables["OBJ_DIR"] = namespace.relative_object_dir
    return build_profile, cc_identity, toolchain, make_variables, namespace


def namespace_for(
    profile: str, cc: str = "gcc", mode: str = "debug",
) -> build_output.BuildOutputNamespace:
    return _resolved_build(profile, cc, mode)[4]


def identity_for(profile: str, cc: str = "gcc", mode: str = "debug") -> str:
    build_profile, cc_identity, _toolchain, make_variables, namespace = _resolved_build(
        profile, cc, mode,
    )
    return common.value_identity({
        "profile": profile,
        "profile_identity": config.profile_identity("build", profile),
        "repository": common.git_identity(),
        "inputs": {
            "architecture": make_variables["ARCH"],
            "mode": mode,
            "compiler": cc,
            "make_variables": make_variables,
            "compiler_identity": cc_identity,
            "build_output_namespace_identity": namespace.identity,
        },
    })


def run(argument: argparse.Namespace) -> int:
    profile = argument.profile
    cc = getattr(argument, "cc", "gcc")
    mode = getattr(argument, "mode", "debug")
    try:
        resolved = _resolved_build(profile, cc, mode)
        with build_output.namespace_lock(resolved[4], exclusive=True):
            return _run_locked(argument, resolved)
    except (config.ConfigError, build_output.BuildOutputError) as error:
        print(f"build: {error}")
        return 1


def _run_locked(
    argument: argparse.Namespace,
    resolved: tuple[
        dict[str, object], str, str, dict[str, str],
        build_output.BuildOutputNamespace,
    ],
) -> int:
    profile = argument.profile
    cc = getattr(argument, "cc", "gcc")
    mode = getattr(argument, "mode", "debug")
    forced_rebuild = getattr(argument, "f", False)
    output_mode = getattr(argument, "output", "live")
    build_profile, cc_identity, toolchain, make_variables, namespace = resolved
    start_repository = common.git_identity()
    build_identity = identity_for(profile, cc, mode)
    result_dir = common.REPO_ROOT / "output" / "scaffold-results" / "build" / build_identity
    result_dir.mkdir(parents=True, exist_ok=True)
    result_path = result_dir / "result.json"
    result_path.unlink(missing_ok=True)
    generated_makefile = result_dir / "build.mk"
    artifact_manifest = result_dir / "artifacts"
    metadata_path = result_dir / "build-metadata"
    templates = build_profile.get("artifacts", [])
    assert isinstance(templates, list)
    profile_validation = build_profile.get("validation", [])
    mode_validation = build_profile.get(f"{mode}_validation", [])
    if not isinstance(profile_validation, list) or not isinstance(mode_validation, list):
        print("build: validation fields must be arrays")
        return 1
    validation_ids = [
        *profile_validation,
        *mode_validation,
    ]
    try:
        artifact_validation.validate_ids([str(item) for item in validation_ids])
    except ValueError as error:
        print(f"build: {error}")
        return 1
    _write_makefile(
        generated_makefile, artifact_manifest, metadata_path,
        str(build_profile["make_target"]), templates,
        [str(item) for item in validation_ids],
    )
    artifact_manifest.unlink(missing_ok=True)
    metadata_path.unlink(missing_ok=True)

    argv = ["make", "-f", "Makefile", "-f", str(generated_makefile)]
    argv.extend(f"{key}={value}" for key, value in make_variables.items())
    if forced_rebuild is True:
        argv.append("-B")
    argv.extend(("-j", "2", "scaffold-profile-artifacts"))
    print(f"build {profile}: mode={mode} compiler={toolchain}", flush=True)
    try:
        command_result = common.run_command(
            argv, log_path=result_dir / "build.log", execution_timeout=1800,
            output_mode=output_mode,
        )
    except KeyboardInterrupt:
        return 130
    except OSError as error:
        print(f"build: could not launch {argv[0]}: {error}")
        return 1

    try:
        artifact_specs = _read_artifact_manifest(artifact_manifest)
        metadata = _read_metadata(metadata_path)
    except (OSError, ValueError) as error:
        print(f"build: could not read generated build description: {error}")
        artifact_specs = []
        metadata = {}
    if command_result.exit_code == 0 \
            and metadata.get("object_dir") != namespace.relative_object_dir:
        print("build: Make object directory does not match resolved namespace")
        command_result = common.CommandResult(
            command_result.argv, 1, command_result.duration_seconds,
            command_result.timed_out,
        )
    validation_results: list[dict[str, object]] = []
    if command_result.exit_code == 0:
        for validation_id in validation_ids:
            try:
                validation_result = artifact_validation.run(
                    str(validation_id), metadata, result_dir=result_dir,
                    output_mode=output_mode,
                )
            except (OSError, KeyError, ValueError) as error:
                print(f"build: validation {validation_id} failed to start: {error}")
                command_result = common.CommandResult(
                    command_result.argv, 1, command_result.duration_seconds,
                    command_result.timed_out,
                )
                validation_results.append({
                    "id": str(validation_id),
                    "status": "ERROR",
                    "error": str(error),
                })
                break
            validation_results.append({
                "id": str(validation_id),
                "status": "PASS" if validation_result.exit_code == 0 and not validation_result.timed_out else "FAIL",
                "command": validation_result.argv,
                "exit_code": validation_result.exit_code,
                "duration_seconds": validation_result.duration_seconds,
                "timed_out": validation_result.timed_out,
            })
            if validation_result.exit_code != 0 or validation_result.timed_out:
                command_result = common.CommandResult(
                    command_result.argv, validation_result.exit_code or 1,
                    command_result.duration_seconds + validation_result.duration_seconds,
                    validation_result.timed_out,
                )
                break
    if command_result.exit_code == 0 and len(artifact_specs) != len(templates):
        print("build: generated artifact manifest does not match profile")
        command_result = common.CommandResult(
            command_result.argv, 1, command_result.duration_seconds,
            command_result.timed_out,
        )
    if not artifact_specs and command_result.exit_code != 0:
        missing = [str(item["path"]) for item in templates]
    else:
        missing = [str(path.relative_to(common.REPO_ROOT)) for _, path in artifact_specs if not path.is_file()]
    source_license_error = None
    source_license_closure = None
    try:
        source_license_closure = build_source_license_closure(
            common.REPO_ROOT,
            metadata.get("build_source_inputs", "").split(),
            metadata.get("build_dependency_records", "").split(),
        ) if command_result.exit_code == 0 else None
        artifacts = [
            dict(common.file_identity(path), role=role)
            for role, path in artifact_specs if path.is_file()
        ]
    except ValueError as error:
        print(f"build: generated artifact or source-license closure is invalid: {error}")
        source_license_error = str(error)
        artifacts = []
        command_result = common.CommandResult(
            command_result.argv, 1, command_result.duration_seconds,
            command_result.timed_out,
        )
    end_repository = common.git_identity()
    repository_stable = all((
        start_repository.get("commit") == end_repository.get("commit"),
        start_repository.get("content_identity") == end_repository.get("content_identity"),
        start_repository.get("commit") not in {None, "unknown"},
        start_repository.get("content_identity") not in {None, "unavailable"},
        end_repository.get("commit") not in {None, "unknown"},
        end_repository.get("content_identity") not in {None, "unavailable"},
    ))
    if not repository_stable:
        source_license_error = "repository content changed during build"
        command_result = common.CommandResult(
            command_result.argv, 1, command_result.duration_seconds,
            command_result.timed_out,
        )
    status = "PASS" if command_result.exit_code == 0 and not missing else "FAIL"

    test_catalog = None
    if str(build_profile.get("personality")) == "integration":
        try:
            test_catalog = catalog.discover_all(common.REPO_ROOT)
        except catalog.CatalogError as error:
            print(f"build: test catalog discovery failed: {error}")
            return 1
    kernel_closure_path = metadata.get("kernel_closure")
    kernel_closure = None
    if kernel_closure_path and (common.REPO_ROOT / kernel_closure_path).is_file():
        kernel_closure = json.loads((common.REPO_ROOT / kernel_closure_path).read_text())
    result = {
        "schema": "scaffold.build-result.v1",
        "transaction": "build",
        "profile": profile,
        "build_identity": build_identity,
        "status": status,
        "repository": start_repository,
        "repository_stable": repository_stable,
        "profile_identity": config.profile_identity("build", profile),
        "inputs": {
            "architecture": make_variables["ARCH"],
            "mode": mode,
            "compiler": cc,
            "make_variables": make_variables,
            "config_identity": config.profile_identity("build", profile),
            "compiler_identity": cc_identity,
            "validation": validation_ids,
        },
        "build_output_namespace": {
            "identity": namespace.identity,
            "record": namespace.record,
            "object_dir_observation": metadata.get("object_dir"),
        },
        "artifacts": artifacts,
        "source_license_closure": source_license_closure,
        "kernel_closure": kernel_closure,
        "source_license_error": source_license_error,
        "validations": validation_results,
        "test_catalog": test_catalog,
        "exit_code": command_result.exit_code,
        "duration_seconds": command_result.duration_seconds,
        "command": command_result.argv,
        "finished_at": common.utc_now(),
    }
    common.write_json(result_path, result)
    print(f"build {profile}: {status} artifacts={len(artifacts)}")
    if missing:
        print(f"missing artifacts: {', '.join(missing)}")

    return 0 if status == "PASS" else 1
