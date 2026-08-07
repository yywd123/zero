#!/usr/bin/env python3
from __future__ import annotations

import argparse
import signal
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import build
import check
import debug


def parser() -> argparse.ArgumentParser:
    root = argparse.ArgumentParser(
        prog="scaffold",
        description="Zero build, repository check, and debug transactions",
    )
    subcommands = root.add_subparsers(dest="transaction", required=True)

    build_parser = subcommands.add_parser("build", help="build and verify artifacts")
    build_parser.add_argument("profile", choices=("production-generic",))
    build_parser.add_argument("--mode", choices=("debug", "release"), default="debug")
    build_parser.add_argument("--cc", default="gcc", help="C compiler passed to Make")

    check_parser = subcommands.add_parser("check", help="check repository content")
    check_parser.add_argument("profile", choices=("repository",))

    debug_parser = subcommands.add_parser("debug", help="run and preserve a debug profile")
    debug_parser.add_argument("profile", choices=tuple(debug.PROFILES))
    return root


def main() -> int:
    def interrupted(_signum: int, _frame: object) -> None:
        raise KeyboardInterrupt

    signal.signal(signal.SIGHUP, interrupted)
    signal.signal(signal.SIGTERM, interrupted)
    arguments = parser().parse_args()
    if arguments.transaction == "build":
        return build.run_production_generic(arguments.mode, arguments.cc)
    if arguments.transaction == "check":
        return check.run_repository()
    if arguments.transaction == "debug":
        return debug.run(arguments.profile)
    raise AssertionError(f"unhandled transaction: {arguments.transaction}")


if __name__ == "__main__":
    raise SystemExit(main())
