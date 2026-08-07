#!/usr/bin/env python3
from __future__ import annotations
import debug
import check
import build

import argparse
import signal
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))


def parser() -> argparse.ArgumentParser:
    root = argparse.ArgumentParser(
        prog="scaffold",
        description="Zero build, repository check, and debug transactions",
    )
    subcommands = root.add_subparsers(dest="transaction", required=True)

    build.register_cli_argparser(subcommands)
    check.register_cli_argparser(subcommands)
    debug.register_cli_argparser(subcommands)

    return root


def main() -> int:
    def interrupted(_signum: int, _frame: object) -> None:
        raise KeyboardInterrupt

    signal.signal(signal.SIGHUP, interrupted)
    signal.signal(signal.SIGTERM, interrupted)
    arguments = parser().parse_args()
    if arguments.transaction == "build":
        return build.run(arguments)
    if arguments.transaction == "check":
        return check.run(arguments)
    if arguments.transaction == "debug":
        return debug.run(arguments)
    raise AssertionError(f"unhandled transaction: {arguments.transaction}")


if __name__ == "__main__":
    raise SystemExit(main())
