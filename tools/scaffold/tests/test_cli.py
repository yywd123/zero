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
        self.assertIn("{build,check,debug,image,release,plan,debug-matrix,decode-dump}", message)

    def test_matrix_command_uses_declared_shape(self) -> None:
        arguments = cli.parser().parse_args(["debug-matrix", "topology"])
        self.assertEqual(arguments.profile, "topology")
        self.assertFalse(arguments.continue_on_error)

    def test_matrix_command_accepts_factor_filters(self) -> None:
        arguments = cli.parser().parse_args([
            "debug-matrix", "topology", "--filter", "qemu_smp=1,8",
        ])
        self.assertEqual(arguments.filter, ["qemu_smp=1,8"])

    def test_matrix_command_accepts_continue_on_error(self) -> None:
        arguments = cli.parser().parse_args([
            "debug-matrix", "topology", "--continue-on-error",
        ])
        self.assertTrue(arguments.continue_on_error)

    def test_decode_dump_command(self) -> None:
        arguments = cli.parser().parse_args([
            "decode-dump", "-", "--include", "zero.dump.ring.v1",
            "--exclude", "zero.dump.stop.v1",
        ])
        self.assertEqual(arguments.command, "decode-dump")
        self.assertEqual(arguments.serial, "-")
        self.assertEqual(arguments.includes, ["zero.dump.ring.v1"])
        self.assertEqual(arguments.excludes, ["zero.dump.stop.v1"])


if __name__ == "__main__":
    unittest.main()
