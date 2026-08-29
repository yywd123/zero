from __future__ import annotations

import contextlib
import io
import signal
import subprocess
import unittest
import sys
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import cli
import common


class CliTests(unittest.TestCase):
    def test_host_signal_handler_is_typed_without_reclassifying_sigint(self) -> None:
        for signum in (signal.SIGHUP, signal.SIGTERM):
            with self.subTest(signum=signum), self.assertRaises(
                common.HostTerminationInterrupt,
            ):
                cli._host_termination(signum, None)
        self.assertNotIsInstance(KeyboardInterrupt(), common.HostTerminationInterrupt)

    def test_main_installs_only_host_termination_handlers(self) -> None:
        arguments = type("Arguments", (), {"command": "build"})()
        with mock.patch("cli.signal.signal") as install, \
                mock.patch("cli.parser") as parser, \
                mock.patch("cli.build.run", return_value=0):
            parser.return_value.parse_args.return_value = arguments
            self.assertEqual(cli.main(), 0)
        self.assertEqual(install.call_args_list, [
            mock.call(signal.SIGHUP, cli._host_termination),
            mock.call(signal.SIGTERM, cli._host_termination),
        ])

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
        self.assertIn("prepare", message)

    def test_prepare_command_shape(self) -> None:
        arguments = cli.parser().parse_args([
            "prepare", "ovmf", "--network-policy", "deny",
            "--add-source", "ovmf=project:cache/OVMF.fd",
        ])
        self.assertEqual(arguments.command, "prepare")
        self.assertEqual(arguments.resource, "ovmf")
        self.assertEqual(arguments.network_policy, "deny")
        self.assertEqual(arguments.add_source, ["ovmf=project:cache/OVMF.fd"])

    def test_debug_auto_prepare_override_shape(self) -> None:
        arguments = cli.parser().parse_args([
            "debug", "qemu-integration-auto-prepare",
            "--network-policy", "deny",
            "--add-source", "ovmf=project:cache/first.fd",
            "--add-source", "ovmf=file:///tmp/second.fd",
        ])
        self.assertEqual(arguments.network_policy, "deny")
        self.assertEqual(arguments.add_source, [
            "ovmf=project:cache/first.fd", "ovmf=file:///tmp/second.fd",
        ])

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

    def test_non_prepare_import_and_parser_paths_ignore_broken_effect_modules(self) -> None:
        script = f"""
import importlib.abc
import pathlib
import sys
import tempfile

sys.path.insert(0, {str(Path(__file__).resolve().parents[1])!r})
blocked = {{'prepare_store', 'prepare_transaction', 'https_source_supervisor', 'prepared_input'}}

class Blocker(importlib.abc.MetaPathFinder):
    def find_spec(self, fullname, path, target=None):
        if fullname in blocked:
            raise ImportError(f'blocked {{fullname}}')
        return None

sys.meta_path.insert(0, Blocker())
import cli
import integration_runner
import production_runner
import qemu_process

parser = cli.parser()
parser.parse_args(['build', 'kernel'])
parser.parse_args(['check', '--output', 'quiet'])
parser.parse_args(['debug', 'host-unittest'])
with tempfile.TemporaryDirectory() as directory:
    root = pathlib.Path(directory)
    status = qemu_process.main([
        '--timeout', '2', '--qmp', str(root / 'qmp.sock'),
        '--timeout-marker', str(root / 'timeout'), '--log', str(root / 'log'),
        '--', sys.executable, '-c', 'raise SystemExit(0)',
    ])
    if status != 0:
        raise SystemExit(status)
if blocked.intersection(sys.modules):
    raise SystemExit('effect module entered non-Prepare import closure')
"""
        result = subprocess.run(
            [sys.executable, "-c", script], text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_explicit_prepare_reports_broken_effect_import(self) -> None:
        script = f"""
import builtins
import sys
sys.path.insert(0, {str(Path(__file__).resolve().parents[1])!r})
import cli
original_import = builtins.__import__
def blocked(name, *args, **kwargs):
    if name == 'prepare_store':
        raise ImportError('blocked prepare_store')
    return original_import(name, *args, **kwargs)
builtins.__import__ = blocked
sys.argv = ['scaffold', 'prepare', 'ovmf']
raise SystemExit(cli.main())
"""
        result = subprocess.run(
            [sys.executable, "-c", script], text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        )
        self.assertEqual(result.returncode, 1)
        self.assertIn("prepare: effect modules are unavailable", result.stdout)
        self.assertIn("blocked prepare_store", result.stdout)


if __name__ == "__main__":
    unittest.main()
