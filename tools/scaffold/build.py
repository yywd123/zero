from __future__ import annotations

import os
import argparse
from pathlib import Path

import common
import config
import catalog


BUILD_VALIDATIONS = {
    "lto": "check-lto",
    "efi-reproducible": "check-efi-reproducible",
    "release-artifacts": "check-release-artifacts",
}

def register_cli_argparser(subcommands : argparse._SubParsersAction[argparse.ArgumentParser]) -> None:
    build_parser = subcommands.add_parser("build", help="build and verify artifacts")
    build_parser.add_argument("profile", nargs='?', default="production-generic", help="profile to be built")
    build_parser.add_argument("-f", default=False, help="forced rebuild", action="store_true")
    build_parser.add_argument("--mode", choices=("debug", "release"), default="debug", help="build mode")
    build_parser.add_argument("--cc", default="gcc", help="C compiler passed to Make")
    build_parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def identity_for(profile: str, cc: str = "gcc", mode: str = "debug") -> str:
    build_profile = config.build_profile(profile)
    configured_vars = build_profile.get("make_vars", {})
    if not isinstance(configured_vars, dict):
        raise config.ConfigError("make_vars must be a table")
    make_variables = {
        "ARCH": str(build_profile.get("architecture", "x86_64")),
        "BUILD_MODE": mode,
        "BUILD_PLATFORM": "linux",
        "CC": cc,
        "PRODUCTION_INIT_PROFILE": "generic",
        "QEMU_INTEGRATION_TEST": "0",
    }
    make_variables.update({str(key): str(value) for key, value in configured_vars.items()})
    return common.value_identity({
        "profile": profile,
        "profile_identity": config.profile_identity("build", profile),
        "repository": common.git_identity(),
        "inputs": {
            "architecture": make_variables["ARCH"],
            "mode": mode,
            "compiler": cc,
            "make_variables": make_variables,
            "compiler_identity": common.command_identity([cc, "--version"]),
        },
    })

def run(argument : argparse.Namespace) -> int:
    profile = argument.profile
    cc = getattr(argument, "cc", "gcc")
    mode = getattr(argument, "mode", "debug")
    forced_rebuild = getattr(argument, "f", False)
    output_mode = getattr(argument, "output", "live")

    try:
        build_profile = config.build_profile(profile)
    except config.ConfigError as error:
        print(f"build: {error}")
        return 1

    cc_identity = common.command_identity([cc, "--version"])
    toolchain = "clang" if "clang" in cc_identity.lower() else "gcc"
    configured_vars = build_profile.get("make_vars", {})
    if not isinstance(configured_vars, dict):
        print("build: make_vars must be a table")
        return 1
    make_variables = {
        "ARCH": str(build_profile.get("architecture", "x86_64")),
        "BUILD_MODE": mode,
        "BUILD_PLATFORM": "linux",
        "CC": cc,
        "PRODUCTION_INIT_PROFILE": "generic",
        "QEMU_INTEGRATION_TEST": "0",
    }
    make_variables.update({str(key): str(value) for key, value in configured_vars.items()})
    argv = ["make"]
    argv.extend(f"{key}={value}" for key, value in make_variables.items())
    if forced_rebuild is True:
        argv.append("-B")
    argv.extend(("-j", str(os.cpu_count() or 1), str(build_profile["make_target"])))
    validation_ids = [
        *build_profile.get("validation", []),
        *build_profile.get(f"{mode}_validation", []),
    ]
    try:
        validation_targets = [BUILD_VALIDATIONS[str(item)] for item in validation_ids]
    except KeyError as error:
        print(f"build: unknown validation ID: {error.args[0]}")
        return 1
    argv.extend(str(target) for target in validation_targets)
    print(f"build {profile}: mode={mode} compiler={toolchain}", flush=True)
    try:
        result_dir = common.REPO_ROOT / "output" / "scaffold-results" / "build"
        result_dir.mkdir(parents=True, exist_ok=True)
        build_identity = identity_for(profile, cc, mode)
        command_result = common.run_command(
            argv, log_path=result_dir / f"{build_identity}.log", execution_timeout=1800,
            output_mode=output_mode,
        )
    except KeyboardInterrupt:
        return 130
    except OSError as error:
        print(f"build: could not launch {argv[0]}: {error}")
        return 1

    templates = build_profile.get("artifacts", [])
    if not isinstance(templates, list):
        print("build: artifacts must be an array")
        return 1
    values = {"mode": mode, "compiler": toolchain}
    try:
        artifact_specs = [
            (str(template["role"]), common.REPO_ROOT / str(template["path"]).format(**values))
            for template in templates
        ]
    except KeyError as error:
        print(f"build: unknown artifact template field: {error}")
        return 1
    missing = [str(path.relative_to(common.REPO_ROOT)) for _, path in artifact_specs if not path.is_file()]
    artifacts = [dict(common.file_identity(path), role=role) for role, path in artifact_specs if path.is_file()]
    status = "PASS" if command_result.exit_code == 0 and not missing else "FAIL"

    build_identity = identity_for(profile, cc, mode)
    test_catalog = None
    if str(build_profile.get("personality")) == "integration":
        try:
            test_catalog = catalog.discover_all(common.REPO_ROOT)
        except catalog.CatalogError as error:
            print(f"build: test catalog discovery failed: {error}")
            return 1
    result = {
        "schema": "scaffold.build-result.v1",
        "transaction": "build",
        "profile": profile,
        "build_identity": build_identity,
        "status": status,
        "repository": common.git_identity(),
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
        "artifacts": artifacts,
        "test_catalog": test_catalog,
        "exit_code": command_result.exit_code,
        "duration_seconds": command_result.duration_seconds,
        "command": command_result.argv,
        "finished_at": common.utc_now(),
    }
    common.write_json(result_dir / f"{build_identity}.json", result)
    common.write_json(result_dir / f"{profile}.latest.json", result)
    print(f"build {profile}: {status} artifacts={len(artifacts)}")
    if missing:
        print(f"missing artifacts: {', '.join(missing)}")

    return 0 if status == "PASS" else 1
