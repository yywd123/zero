from __future__ import annotations

import argparse
import signal
import sys
from pathlib import Path

import common
from qmp import quit_qemu


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--timeout", type=int, required=True)
    parser.add_argument("--qmp", type=Path, required=True)
    parser.add_argument("--timeout-marker", type=Path, required=True)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    arguments = parser.parse_args(argv)
    command = arguments.command
    if command[:1] == ["--"]:
        command = command[1:]
    if not command:
        parser.error("QEMU command is required after --")

    def interrupted(_signum: int, _frame: object) -> None:
        raise KeyboardInterrupt

    for signum in (signal.SIGHUP, signal.SIGTERM):
        signal.signal(signum, interrupted)

    def timeout() -> None:
        arguments.timeout_marker.touch()
        quit_qemu(arguments.qmp)

    try:
        result = common.run_command(
            command,
            output_mode="quiet",
            log_path=arguments.log,
            execution_timeout=arguments.timeout,
            termination_timeout=5,
            timeout_handler=timeout,
        )
    except KeyboardInterrupt:
        return 130
    return result.exit_code


if __name__ == "__main__":
    sys.exit(main())
