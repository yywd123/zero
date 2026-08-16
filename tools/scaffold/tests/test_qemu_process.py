from __future__ import annotations

import subprocess
import sys
import tempfile
import time
import unittest
import argparse
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import qemu_process


SCAFFOLD_DIR = Path(__file__).resolve().parents[1]
HELPER = SCAFFOLD_DIR / "qemu_process.py"


class QemuProcessTests(unittest.TestCase):
    def test_returns_child_status(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result = subprocess.run(
                [
                    sys.executable, str(HELPER), "--timeout", "5",
                    "--qmp", str(root / "qmp.sock"),
                    "--timeout-marker", str(root / "timeout"),
                    "--log", str(root / "qemu.log"), "--",
                    sys.executable, "-c", "raise SystemExit(7)",
                ],
                check=False,
            )
            self.assertEqual(result.returncode, 7)
            self.assertFalse((root / "timeout").exists())

    def test_timeout_is_bounded_when_qmp_is_unavailable(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            started = time.monotonic()
            result = subprocess.run(
                [
                    sys.executable, str(HELPER), "--timeout", "1",
                    "--qmp", str(root / "missing.sock"),
                    "--timeout-marker", str(root / "timeout"),
                    "--log", str(root / "qemu.log"), "--",
                    sys.executable, "-c", "import time; time.sleep(30)",
                ],
                check=False,
                timeout=5,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertTrue((root / "timeout").is_file())
            self.assertLess(time.monotonic() - started, 4)

    def test_complete_envelope_returns_image_base(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin reason=test-pass image_base=0000000001000000\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            self.assertEqual(
                qemu_process._complete_envelope(serial),
                (True, 0x1000000, "test-pass"),
            )

    def test_incomplete_envelope_is_not_attachable(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin reason=panic image_base=0\n",
                encoding="ascii",
            )
            self.assertEqual(qemu_process._complete_envelope(serial), (False, None, None))

    def test_interactive_skip_finalizes_without_gdb(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin reason=test-fail image_base=1000000\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            result_path = root / "gdb-result.txt"
            status = qemu_process._run_interactive(argparse.Namespace(
                timeout=5,
                qmp=root / "missing-qmp.sock",
                timeout_marker=root / "timeout",
                log=root / "process.log",
                serial=serial,
                symbols=root / "libzero.so",
                gdb_result=result_path,
                gdb_skip_reason="port-in-use",
            ), [sys.executable, "-c", "import time; time.sleep(30)"])
            self.assertNotEqual(status, 0)
            self.assertEqual(
                result_path.read_text(encoding="ascii"),
                "gdb_attach=skipped\nreason=port-in-use\n",
            )
            self.assertFalse((root / "timeout").exists())

    def test_pass_envelope_does_not_launch_gdb(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin reason=test-pass image_base=1000000\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            with mock.patch("qemu_process._run_gdb") as run_gdb:
                status = qemu_process._run_interactive(argparse.Namespace(
                    timeout=5,
                    qmp=root / "missing-qmp.sock",
                    timeout_marker=root / "timeout",
                    log=root / "process.log",
                    serial=serial,
                    symbols=root / "libzero.so",
                    gdb_result=root / "gdb-result.txt",
                    gdb_skip_reason=None,
                ), [sys.executable, "-c", "raise SystemExit(0)"])
            self.assertEqual(status, 0)
            run_gdb.assert_not_called()

    def test_gdb_uses_the_calling_terminal(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin reason=test-fail image_base=1000000\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            terminal_path = root / "terminal"
            terminal_path.touch()
            result_path = root / "gdb-result.txt"
            # pytest capture replaces sys.stdin with a non-fileno object, so the
            # GDB branch would be skipped; simulate the interactive terminal by
            # giving stdin a fileno (os.ttyname is mocked below regardless).
            with mock.patch.object(sys.stdin, "fileno", return_value=0), \
                    mock.patch("qemu_process.os.ttyname", return_value=str(terminal_path)), \
                    mock.patch("qemu_process.shutil.which", return_value="/usr/bin/gdb"), \
                    mock.patch("qemu_process._decode_for_gdb", return_value=(
                        "decoded dump\n", 0x1000000,
                    )) as decode, \
                    mock.patch("qemu_process._run_gdb", return_value=0) as run_gdb:
                qemu_process._run_interactive(argparse.Namespace(
                    timeout=5,
                    qmp=root / "missing-qmp.sock",
                    timeout_marker=root / "timeout",
                    log=root / "process.log",
                    serial=serial,
                    symbols=root / "libzero.so",
                    gdb_result=result_path,
                    gdb_skip_reason=None,
                ), [sys.executable, "-c", "import time; time.sleep(30)"])
            self.assertEqual(run_gdb.call_args.args[1].name, str(terminal_path))
            decode.assert_called_once_with(serial, root / "libzero.so")
            self.assertTrue(any(
                item.startswith("add-symbol-file ") for item in run_gdb.call_args.args[0]
            ))
            argv = run_gdb.call_args.args[0]
            add_symbols = next(
                index for index, item in enumerate(argv) if item.startswith("add-symbol-file ")
            )
            self.assertLess(argv.index("set confirm off"), add_symbols)
            self.assertGreater(argv.index("set confirm on"), add_symbols)
            self.assertIn(b"decoded dump\n", terminal_path.read_bytes())

    def test_interactive_skips_when_stdin_is_not_a_terminal(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin reason=test-fail image_base=1000000\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            result_path = root / "gdb-result.txt"
            with mock.patch.object(
                    sys.stdin, "fileno", side_effect=OSError("not a tty")), \
                    mock.patch("qemu_process.os.ttyname"), \
                    mock.patch("qemu_process.shutil.which", return_value="/usr/bin/gdb"), \
                    mock.patch("qemu_process._run_gdb") as run_gdb:
                status = qemu_process._run_interactive(argparse.Namespace(
                    timeout=5,
                    qmp=root / "missing-qmp.sock",
                    timeout_marker=root / "timeout",
                    log=root / "process.log",
                    serial=serial,
                    symbols=root / "libzero.so",
                    gdb_result=result_path,
                    gdb_skip_reason=None,
                ), [sys.executable, "-c", "import time; time.sleep(30)"])
            self.assertNotEqual(status, 0)
            run_gdb.assert_not_called()
            self.assertEqual(
                result_path.read_text(encoding="ascii"),
                "gdb_attach=skipped\nreason=interactive-terminal-missing\n",
            )

    def test_gdb_owns_terminal_foreground_while_running(self) -> None:
        terminal = mock.Mock()
        terminal.fileno.return_value = 7
        gdb = mock.Mock(pid=1234)
        gdb.wait.return_value = 0
        with mock.patch("qemu_process.os.tcgetpgrp", return_value=99), \
                mock.patch("qemu_process.subprocess.Popen", return_value=gdb), \
                mock.patch("qemu_process._set_terminal_foreground") as foreground, \
                mock.patch("qemu_process.os.killpg"):
            self.assertEqual(qemu_process._run_gdb(["gdb"], terminal), 0)
        self.assertEqual(foreground.call_args_list, [mock.call(7, 1234), mock.call(7, 99)])


if __name__ == "__main__":
    unittest.main()
