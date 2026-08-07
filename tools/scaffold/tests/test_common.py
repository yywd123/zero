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


if __name__ == "__main__":
    unittest.main()
