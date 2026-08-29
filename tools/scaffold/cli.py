#!/usr/bin/env python3
from __future__ import annotations
import debug
import check
import build
import plan
import image_transaction
import release
import matrix
import dump_decode
import common

import argparse
import signal
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))


class HelpfulArgumentParser(argparse.ArgumentParser):
    command_parsers: dict[str, argparse.ArgumentParser]

    def error(self, message: str) -> None:
        self.print_help(sys.stderr)
        self.exit(2, f"\n{self.prog}: error: {message}\n")

    def parse_args(self, args=None, namespace=None):
        arguments, remaining = self.parse_known_args(args, namespace)
        if remaining:
            selected = getattr(arguments, "command", None)
            target = getattr(self, "command_parsers", {}).get(selected, self)
            target.error(f"unrecognized arguments: {' '.join(remaining)}")
        return arguments


def parser() -> argparse.ArgumentParser:
    root = HelpfulArgumentParser(
        prog="scaffold",
        description="Zero build, repository check, and debug transactions",
    )
    subcommands = root.add_subparsers(
        dest="command", required=True, parser_class=HelpfulArgumentParser,
    )

    build.register_cli_argparser(subcommands)
    check.register_cli_argparser(subcommands)
    debug.register_cli_argparser(subcommands)
    image_transaction.register_cli_argparser(subcommands)
    release.register_cli_argparser(subcommands)
    plan.register_cli_argparser(subcommands)
    matrix.register_cli_argparser(subcommands)
    dump_decode.register_cli_argparser(subcommands)
    prepare_parser = subcommands.add_parser(
        "prepare", help="acquire or reuse one exact configured workspace resource",
    )
    prepare_parser.add_argument("resource")
    prepare_parser.add_argument(
        "--network-policy", choices=("allow-https", "deny"), default="allow-https",
    )
    prepare_parser.add_argument(
        "--add-source", action="append", default=[], metavar="RESOURCE=LOCATOR",
    )
    root.command_parsers = subcommands.choices

    return root


def _host_termination(_signum: int, _frame: object) -> None:
    raise common.HostTerminationInterrupt


def main() -> int:
    signal.signal(signal.SIGHUP, _host_termination)
    signal.signal(signal.SIGTERM, _host_termination)
    arguments = parser().parse_args()
    if arguments.command == "build":
        return build.run(arguments)
    if arguments.command == "check":
        return check.run(arguments)
    if arguments.command == "debug":
        return debug.run(arguments)
    if arguments.command == "image":
        return image_transaction.run(arguments)
    if arguments.command == "release":
        return release.run(arguments)
    if arguments.command == "plan":
        return plan.run(arguments)
    if arguments.command == "debug-matrix":
        return matrix.run(arguments)
    if arguments.command == "decode-dump":
        return dump_decode.run(arguments)
    if arguments.command == "prepare":
        try:
            import prepare_command
        except ImportError as error:
            print(f"prepare: effect modules are unavailable: {error}")
            return 1
        return prepare_command.run(arguments)
    raise AssertionError(f"unhandled command: {arguments.command}")


if __name__ == "__main__":
    raise SystemExit(main())
