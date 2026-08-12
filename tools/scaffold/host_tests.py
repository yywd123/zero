from __future__ import annotations

import argparse
import contextlib
import os
import subprocess
import tempfile
import time
from pathlib import Path

import common


TESTS: dict[str, tuple[str, ...]] = {
    "registry-backend": (
        "user/service/registry_backend.c",
        "hosttests/registry_backend_test.c",
    ),
    "registry-actor": (
        "user/service/registry_backend.c",
        "user/service/registry_actor.c",
        "src/service/registry/registry.c",
        "src/service/registry/registry_wire.c",
        "src/service/registry/registry_worker.c",
        "hosttests/registry_actor_test.c",
    ),
    "supervisor-backend": (
        "user/service/supervisor_backend.c",
        "hosttests/supervisor_backend_test.c",
    ),
}

UNITTEST_SOURCES = (
    "unittests",
    "src/integration/manifest.c",
    "src/integration/user/smoke_supervisor_plan.c",
)


def run(name: str) -> int:
    sources = TESTS.get(name)
    if sources is None:
        raise ValueError(f"unknown host test: {name}")
    with tempfile.TemporaryDirectory(prefix=f"zero-{name}-", dir=os.environ.get("TMPDIR")) as directory:
        output = Path(directory) / "test"
        for compiler in ("gcc", "clang"):
            print(f"{name} host test: compiler={compiler}", flush=True)
            command = [
                compiler, "-std=c23", "-Wall", "-Wextra", "-Werror", "-DZERO_HOST_TEST",
                "-Iinclude", "-include", "include/base.h", *sources, "-o", str(output),
            ]
            result = common.run_command(command, output_mode="live", execution_timeout=120)
            if result.exit_code != 0 or result.timed_out:
                return result.exit_code or 1
            executed = common.run_command([str(output)], output_mode="live", execution_timeout=120)
            if executed.exit_code != 0 or executed.timed_out:
                return executed.exit_code or 1
    return 0


def run_unittest(compiler: str, mode: str) -> int:
    if compiler not in ("gcc", "clang") or mode not in ("debug", "release"):
        raise ValueError("unsupported unittest compiler or mode")
    sources = [
        path for root in UNITTEST_SOURCES
        for path in ((common.REPO_ROOT / root).rglob("*.c") if (common.REPO_ROOT / root).is_dir()
                     else [common.REPO_ROOT / root])
    ]
    with tempfile.TemporaryDirectory(prefix=f"zero-unittest-{compiler}-{mode}-", dir=os.environ.get("TMPDIR")) as directory:
        output = Path(directory) / "unittest"
        command = [
            compiler, "-std=c23", "-g", "-Wall", "-Wextra", "-Werror", "-pthread",
            "-DZERO_HOST_TEST", '-DARCH="x86_64"', '-DBUILD_TRIPLE="scaffold-host-test"',
            "-Iinclude", "-Iinclude/arch/x86_64", "-include", "include/base.h",
            *(str(path) for path in sources), "-o", str(output),
        ]
        result = common.run_command(command, output_mode="live", execution_timeout=600)
        if result.exit_code != 0 or result.timed_out:
            return result.exit_code or 1
        executed = common.run_command([str(output)], output_mode="live", execution_timeout=600)
        return executed.exit_code if not executed.timed_out else 1


def _internal_call(function, args: tuple[object, ...], command: list[str], log_path: Path) -> common.CommandResult:
    started = time.monotonic()
    with log_path.open("w", encoding="utf-8") as log, contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
        status = int(function(*args))
    return common.CommandResult(command, status, time.monotonic() - started, False)


def run_internal(name: str, *, log_path: Path, output_mode: str) -> common.CommandResult:
    return _internal_call(run, (name,), ["internal", f"host-{name}"], log_path)


def run_unittest_internal(compiler: str, mode: str, *, log_path: Path, output_mode: str) -> common.CommandResult:
    return _internal_call(run_unittest, (compiler, mode), ["internal", "host-unittest", compiler, mode], log_path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("test", choices=[*sorted(TESTS), "unittest"])
    parser.add_argument("--compiler", choices=("gcc", "clang"), default="gcc")
    parser.add_argument("--mode", choices=("debug", "release"), default="debug")
    arguments = parser.parse_args(argv)
    try:
        return run_unittest(arguments.compiler, arguments.mode) if arguments.test == "unittest" \
            else run(arguments.test)
    except (OSError, ValueError) as error:
        print(f"host test: {error}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
