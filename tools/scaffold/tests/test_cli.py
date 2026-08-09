from __future__ import annotations

import unittest
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import cli


class CliTests(unittest.TestCase):
    def test_short_build_policy_alias(self) -> None:
        arguments = cli.parser().parse_args(["debug", "qemu-integration", "-P", "reuse"])
        self.assertEqual(arguments.build_policy, "reuse")

    def test_output_mode(self) -> None:
        arguments = cli.parser().parse_args(["check", "--output", "on-failure"])
        self.assertEqual(arguments.output, "on-failure")

    def test_plan_target_does_not_override_root_command(self) -> None:
        arguments = cli.parser().parse_args(["plan", "release", "milestone"])
        self.assertEqual(arguments.command, "plan")
        self.assertEqual(arguments.transaction, "release")


if __name__ == "__main__":
    unittest.main()
