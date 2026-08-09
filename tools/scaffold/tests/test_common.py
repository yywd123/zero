from __future__ import annotations

import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from common import run_command


class CommandRunnerTests(unittest.TestCase):
    def test_command_without_log_path(self) -> None:
        result = run_command(["true"], echo=False)
        self.assertEqual(result.exit_code, 0)
        self.assertFalse(result.timed_out)

    def test_timeout_terminates_process_group(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = run_command(
                ["sh", "-c", "sleep 30"],
                log_path=Path(directory) / "command.log",
                execution_timeout=0.1,
                echo=False,
            )
        self.assertTrue(result.timed_out)

    def test_timeout_runs_handler_before_termination(self) -> None:
        calls: list[str] = []
        result = run_command(
            ["python3", "-c", "import time; time.sleep(10)"],
            echo=False,
            execution_timeout=0.1,
            termination_timeout=0.1,
            timeout_handler=lambda: calls.append("timeout"),
        )
        self.assertTrue(result.timed_out)
        self.assertEqual(calls, ["timeout"])
        self.assertNotEqual(result.exit_code, 0)

    def test_exited_parent_with_inherited_pipe_is_bounded(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            started = time.monotonic()
            result = run_command(
                ["sh", "-c", "(sleep 30) & exit 0"],
                log_path=Path(directory) / "command.log",
                echo=False,
            )
        self.assertEqual(result.exit_code, 0)
        self.assertLess(time.monotonic() - started, 2.0)

    def test_exited_parent_with_term_ignoring_descendant_is_bounded(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            started = time.monotonic()
            result = run_command(
                ["sh", "-c", "(trap '' TERM; sleep 30) & exit 0"],
                log_path=Path(directory) / "command.log",
                echo=False,
            )
        self.assertEqual(result.exit_code, 0)
        self.assertLess(time.monotonic() - started, 2.0)

    def test_on_failure_requires_log_path(self) -> None:
        with self.assertRaises(ValueError):
            run_command(["false"], output_mode="on-failure")

    def test_quiet_still_writes_log(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "command.log"
            result = run_command(["sh", "-c", "printf hello"], log_path=log, output_mode="quiet")
            self.assertEqual(result.exit_code, 0)
            self.assertEqual(log.read_bytes(), b"hello")


if __name__ == "__main__":
    unittest.main()
