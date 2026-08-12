from __future__ import annotations

import contextlib
import io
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

    def test_invalid_subcommand_argument_prints_available_options(self) -> None:
        error = io.StringIO()
        with contextlib.redirect_stderr(error), self.assertRaises(SystemExit):
            cli.parser().parse_args(["debug", "qemu-integration", "--invalid"])
        message = error.getvalue()
        self.assertIn("--build-policy", message)
        self.assertIn("--image-result", message)

    def test_invalid_root_command_prints_available_commands(self) -> None:
        error = io.StringIO()
        with contextlib.redirect_stderr(error), self.assertRaises(SystemExit):
            cli.parser().parse_args(["missing"])
        message = error.getvalue()
        self.assertIn("{build,check,debug,image,release,plan,debug-matrix,decode-log}", message)

    def test_matrix_command_uses_declared_shape(self) -> None:
        arguments = cli.parser().parse_args(["debug-matrix", "topology-smp"])
        self.assertEqual(arguments.profile, "topology-smp")

    def test_decode_log_command(self) -> None:
        arguments = cli.parser().parse_args(["decode-log", "serial.log", "--raw"])
        self.assertEqual(arguments.command, "decode-log")
        self.assertEqual(arguments.serial, Path("serial.log"))
        self.assertTrue(arguments.raw)


if __name__ == "__main__":
    unittest.main()
