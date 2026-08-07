from __future__ import annotations

import os
import argparse
from pathlib import Path

import common

PROFILES = ("production-generic",)

def register_cli_argparser(subcommands : argparse._SubParsersAction[argparse.ArgumentParser]) -> None:
    build_parser = subcommands.add_parser("build", help="build and verify artifacts")
    build_parser.add_argument("profile", nargs='?', choices=PROFILES, default=PROFILES[0], help="profile to be built")
    build_parser.add_argument("-f", default=False, help="forced rebuild", action="store_true")
    build_parser.add_argument("--mode", choices=("debug", "release"), default="debug", help="build mode")
    build_parser.add_argument("--cc", default="gcc", help="C compiler passed to Make")

def run(argument : argparse.Namespace) -> int:
    profile = argument.profile
    cc = argument.cc
    mode = argument.mode
    forced_rebuild = argument.f

    if profile not in PROFILES:
        print(f'build: invaild profile [{profile}]!')
        return 1

    cc_identity = common.command_identity([cc, "--version"])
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
    cmd = f'make {" ".join([f"{key}={value}" for key, value in make_variables.items()])} -j$(nproc) all'
    if forced_rebuild is True:
        cmd += " -B"

    argv = ["sh", "-c", cmd]
    print(f"build production-generic: mode={mode} compiler={toolchain}", flush=True)
    try:
        result = common.run_command(argv, execution_timeout=1800)
    except KeyboardInterrupt:
        return 130
    except OSError as error:
        print(f"build: could not launch {argv[0]}: {error}")
        return 1

    obj_dir = common.REPO_ROOT / "output" / "obj" / mode / f"x86_64-{toolchain}-production-generic"
    artifact_paths = [
        obj_dir / "libzero.so",
        obj_dir / "zero.efi",
        obj_dir / "src/arch/x86_64/bin/production_init.bin",
    ]
    missing = [str(path.relative_to(common.REPO_ROOT)) for path in artifact_paths if not path.is_file()]
    artifacts = [common.file_identity(path) for path in artifact_paths if path.is_file()]
    status = "PASS" if result.exit_code == 0 and not missing else "FAIL"

    print(f"build production-generic: {status} artifacts={len(artifacts)}")
    if missing:
        print(f"missing artifacts: {', '.join(missing)}")

    return 0 if status == "PASS" else 1
