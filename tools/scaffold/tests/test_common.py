from __future__ import annotations

import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from common import run_logged


class CommandRunnerTests(unittest.TestCase):
    def test_timeout_terminates_process_group(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = run_logged(
                ["sh", "-c", "sleep 30"],
                Path(directory) / "command.log",
                timeout=0.1,
                display=False,
            )
        self.assertTrue(result.timed_out)
        self.assertNotEqual(result.exit_code, 0)

    def test_exited_parent_with_inherited_pipe_is_bounded(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            started = time.monotonic()
            result = run_logged(
                ["sh", "-c", "(sleep 30) & exit 0"],
                Path(directory) / "command.log",
                display=False,
            )
        self.assertEqual(result.exit_code, 0)
        self.assertLess(time.monotonic() - started, 2.0)

    def test_exited_parent_with_term_ignoring_descendant_is_bounded(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            started = time.monotonic()
            result = run_logged(
                ["sh", "-c", "(trap '' TERM; sleep 30) & exit 0"],
                Path(directory) / "command.log",
                display=False,
            )
        self.assertEqual(result.exit_code, 0)
        self.assertLess(time.monotonic() - started, 2.0)


if __name__ == "__main__":
    unittest.main()
