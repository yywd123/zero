from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import qemu_process
import prepared_input
from prepare_model import ResourceIdentity


SCAFFOLD_DIR = Path(__file__).resolve().parents[1]
HELPER = SCAFFOLD_DIR / "qemu_process.py"


class QemuProcessTests(unittest.TestCase):
    def _helper_arguments(
        self,
        root: Path,
        *extra: str,
        command: tuple[str, ...] = ("qemu-system-x86_64",),
    ) -> list[str]:
        return [
            "--timeout", "5",
            "--qmp", str(root / "qmp.sock"),
            "--timeout-marker", str(root / "timeout"),
            "--log", str(root / "qemu.log"),
            *extra,
            "--", *command,
        ]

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

    def test_prepared_firmware_is_verified_and_passed_to_normal_qemu(self) -> None:
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch("qemu_process.os.set_inheritable") as set_inheritable, \
                mock.patch.object(prepared_input, "receive_prepared_input") as receive, \
                mock.patch(
                    "qemu_process.common.run_command",
                    return_value=SimpleNamespace(exit_code=0),
                ) as run_command:
            root = Path(directory)
            received = mock.Mock(
                firmware_fd=17, record_fd=18, record_identity="b" * 64,
                resource_identity=ResourceIdentity("a" * 64, 3),
            )
            receive.return_value = received
            status = qemu_process.main(self._helper_arguments(
                root,
                "--prepared-firmware-fd", "17",
                "--prepared-record-fd", "18",
                "--expected-record-identity", "b" * 64,
                "--expected-resource-identity", ResourceIdentity("a" * 64, 3).encode(),
                "--verification-result", str(root / "verification.json"),
                command=(
                    "qemu-system-x86_64", "-drive",
                    "if=pflash,format=raw,readonly=on,file=/proc/self/fd/17",
                ),
            ))
            verification = json.loads(
                (root / "verification.json").read_text(encoding="ascii"),
            )
        self.assertEqual(status, 0)
        self.assertEqual(set_inheritable.call_args_list, [mock.call(17, False), mock.call(18, False)])
        receive.assert_called_once_with(17, 18, "b" * 64, ResourceIdentity("a" * 64, 3))
        self.assertEqual(run_command.call_args.kwargs["pass_fds"], (17,))
        received.close.assert_called_once_with()
        self.assertEqual(verification["preparation_record_identity"], "b" * 64)
        self.assertEqual(verification["qemu_argv_identity"], qemu_process.common.value_identity(
            ["qemu-system-x86_64", "-drive",
             "if=pflash,format=raw,readonly=on,file=/proc/self/fd/17"],
        ))

    def test_prepared_firmware_is_passed_to_interactive_qemu(self) -> None:
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch("qemu_process.os.set_inheritable"), \
                mock.patch.object(prepared_input, "receive_prepared_input") as receive, \
                mock.patch("qemu_process._run_interactive", return_value=0) as interactive:
            root = Path(directory)
            receive.return_value = mock.Mock(
                firmware_fd=19, record_fd=20, record_identity="c" * 64,
                resource_identity=ResourceIdentity("b" * 64, 5),
            )
            status = qemu_process.main(self._helper_arguments(
                root,
                "--serial", str(root / "serial.log"),
                "--prepared-firmware-fd", "19",
                "--prepared-record-fd", "20",
                "--expected-record-identity", "c" * 64,
                "--expected-resource-identity", ResourceIdentity("b" * 64, 5).encode(),
                "--verification-result", str(root / "verification.json"),
                command=(
                    "qemu-system-x86_64",
                    "-drive=if=pflash,format=raw,readonly=on,file=/proc/self/fd/19",
                ),
            ))
        self.assertEqual(status, 0)
        receive.assert_called_once()
        self.assertEqual(interactive.call_args.kwargs["pass_fds"], (19,))

    def test_backend_status_survives_prepared_input_close_failure(self) -> None:
        for backend_status, expected_status in ((0, 1), (7, 7), (130, 130)):
            with self.subTest(backend_status=backend_status), \
                    tempfile.TemporaryDirectory() as directory, \
                    mock.patch("qemu_process.os.set_inheritable"), \
                    mock.patch.object(prepared_input, "receive_prepared_input") as receive, \
                    mock.patch("qemu_process.AttemptJournal") as journal_type:
                root = Path(directory)
                received = mock.Mock(
                    firmware_fd=17, record_fd=18, record_identity="b" * 64,
                    resource_identity=ResourceIdentity("a" * 64, 3),
                )
                received.close.side_effect = RuntimeError("received close failed")
                receive.return_value = received
                backend_effect: object = KeyboardInterrupt() if backend_status == 130 else (
                    lambda *_args, **_kwargs: SimpleNamespace(exit_code=backend_status)
                )
                with mock.patch(
                    "qemu_process.common.run_command", side_effect=backend_effect,
                ):
                    status = qemu_process.main(self._helper_arguments(
                        root,
                        "--attempt-id", "00000000-0000-0000-0000-000000000001",
                        "--attempt-journal", str(root / "attempt.jsonl"),
                        "--prepared-firmware-fd", "17",
                        "--prepared-record-fd", "18",
                        "--expected-record-identity", "b" * 64,
                        "--expected-resource-identity", ResourceIdentity("a" * 64, 3).encode(),
                        "--verification-result", str(root / "verification.json"),
                        command=(
                            "qemu-system-x86_64", "-drive",
                            "if=pflash,file=/proc/self/fd/17",
                        ),
                    ))
                terminal = journal_type.return_value.append.call_args
                self.assertEqual(status, expected_status)
                self.assertEqual(terminal.args, ("terminal-observed",))
                self.assertEqual(terminal.kwargs["qemu_status"], backend_status)
                self.assertEqual(
                    terminal.kwargs["prepared_input_cleanup_error"]["message"],
                    "received close failed",
                )

    def test_prepared_firmware_identity_is_closed(self) -> None:
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepared_input, "receive_prepared_input") as receive, \
                mock.patch("qemu_process.common.run_command") as run_command:
            root = Path(directory)
            with self.assertRaises(SystemExit):
                qemu_process.main(self._helper_arguments(
                    root, "--prepared-firmware-fd", "17",
                ))
        receive.assert_not_called()
        run_command.assert_not_called()

    def test_prepared_firmware_verification_failure_prevents_qemu_start(self) -> None:
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch("qemu_process.os.set_inheritable"), \
                mock.patch.object(
                    prepared_input, "receive_prepared_input",
                    side_effect=RuntimeError("invalid prepared input"),
                ), mock.patch("qemu_process.common.run_command") as run_command:
            root = Path(directory)
            with self.assertRaisesRegex(RuntimeError, "invalid prepared input"):
                qemu_process.main(self._helper_arguments(
                    root,
                    "--prepared-firmware-fd", "17",
                    "--prepared-record-fd", "18",
                    "--expected-record-identity", "b" * 64,
                    "--expected-resource-identity", ResourceIdentity("a" * 64, 3).encode(),
                    "--verification-result", str(root / "verification.json"),
                    command=(
                        "qemu-system-x86_64", "-drive",
                        "if=pflash,file=/proc/self/fd/17",
                    ),
                ))
        run_command.assert_not_called()

    def test_prepared_firmware_rejects_missing_duplicate_or_mutable_reference(self) -> None:
        commands = (
            ("qemu-system-x86_64",),
            (
                "qemu-system-x86_64", "-drive", "if=pflash,file=/proc/self/fd/17",
                "-drive", "if=pflash,file=/proc/self/fd/17",
            ),
            (
                "qemu-system-x86_64", "-drive", "if=pflash,file=/proc/self/fd/17",
                "-drive", "if=pflash,file=OVMF_CODE.fd",
            ),
            (
                "qemu-system-x86_64", "-drive", "if=pflash,file=/proc/self/fd/17",
                "-bios", "OVMF_CODE.fd",
            ),
        )
        for command in commands:
            with self.subTest(command=command), tempfile.TemporaryDirectory() as directory, \
                    mock.patch("qemu_process.os.set_inheritable"), \
                    mock.patch.object(prepared_input, "receive_prepared_input") as receive, \
                    mock.patch("qemu_process.common.run_command") as run_command:
                receive.return_value = mock.Mock(
                    firmware_fd=17, record_fd=18, record_identity="b" * 64,
                    resource_identity=ResourceIdentity("a" * 64, 3),
                )
                with self.assertRaises(prepared_input.PreparedInputError):
                    qemu_process.main(self._helper_arguments(
                        Path(directory),
                        "--prepared-firmware-fd", "17",
                        "--prepared-record-fd", "18",
                        "--expected-record-identity", "b" * 64,
                        "--expected-resource-identity", ResourceIdentity("a" * 64, 3).encode(),
                        "--verification-result", str(Path(directory) / "verification.json"),
                        command=command,
                    ))
                run_command.assert_not_called()

    def test_prepared_firmware_crosses_helper_and_qemu_execs(self) -> None:
        content = b"prepared firmware"
        digest = hashlib.sha256(content).hexdigest()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "firmware.fd"
            source.write_bytes(content)
            source_fd = os.open(source, os.O_RDONLY | os.O_CLOEXEC)
            try:
                with prepared_input.prepare_file_v1(
                    source_fd, ResourceIdentity(digest, len(content)),
                ) as firmware:
                    result = subprocess.run(
                        [
                            sys.executable, str(HELPER),
                            *self._helper_arguments(
                                root,
                                "--prepared-firmware-fd", str(firmware.firmware_fd),
                                "--prepared-record-fd", str(firmware.record_fd),
                                "--expected-record-identity", firmware.record_identity,
                                "--expected-resource-identity", firmware.resource_identity.encode(),
                                "--verification-result", str(root / "verification.json"),
                                command=(
                                    sys.executable, "-c",
                                    "import os, sys; data = os.read(int(sys.argv[1]), 4096); "
                                    "raise SystemExit(0 if data == bytes.fromhex(sys.argv[2]) else 1)",
                                    str(firmware.firmware_fd), content.hex(), "-drive",
                                    f"if=pflash,file=/proc/self/fd/{firmware.firmware_fd}",
                                ),
                            ),
                        ],
                        pass_fds=(firmware.firmware_fd, firmware.record_fd),
                        check=False,
                    )
            finally:
                os.close(source_fd)
        self.assertEqual(result.returncode, 0)

    def test_complete_envelope_returns_image_base(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=completion reason=test-pass trigger=guest image_base=0000000001000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.test.v1 begin\n"
                "test_result=pass\n"
                "zero.dump.test.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            self.assertEqual(
                qemu_process._complete_envelope(serial),
                (True, 0x1000000, "completion", "test-pass"),
            )

    def test_gdb_attach_policy_uses_typed_classification(self) -> None:
        for reason in ("panic", "kernel-exception", "ist"):
            self.assertTrue(qemu_process._gdb_attachable("fatal", reason))
        self.assertTrue(qemu_process._gdb_attachable("completion", "test-fail"))
        self.assertFalse(qemu_process._gdb_attachable("completion", "test-pass"))
        self.assertFalse(qemu_process._gdb_attachable(
            "completion", "production-acceptance",
        ))
        self.assertFalse(qemu_process._gdb_attachable("diagnostic", "nmi-snapshot"))

    def test_incomplete_envelope_is_not_attachable(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest image_base=0\n",
                encoding="ascii",
            )
            self.assertEqual(qemu_process._complete_envelope(serial), (False, None, None, None))

    def test_mismatched_primary_section_is_not_attachable(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=completion reason=test-fail trigger=guest image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.panic.v1 begin\n"
                "panic: mismatched primary\n"
                "zero.dump.panic.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            self.assertEqual(
                qemu_process._complete_envelope(serial),
                (False, None, None, None),
            )

    def test_interactive_skip_finalizes_without_gdb(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=completion reason=test-fail trigger=guest image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.test.v1 begin\n"
                "test_result=fail\n"
                "zero.dump.test.v1 end\n"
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
                "zero.dump.envelope.v1 begin kind=completion reason=test-pass trigger=guest image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.test.v1 begin\n"
                "test_result=pass\n"
                "zero.dump.test.v1 end\n"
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

    def test_pass_envelope_does_not_bypass_interactive_timeout(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=completion reason=test-pass trigger=guest image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.test.v1 begin\n"
                "test_result=pass\n"
                "zero.dump.test.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            timeout_marker = root / "timeout"
            with mock.patch("qemu_process._run_gdb") as run_gdb:
                status = qemu_process._run_interactive(argparse.Namespace(
                    timeout=0,
                    qmp=root / "missing-qmp.sock",
                    timeout_marker=timeout_marker,
                    log=root / "process.log",
                    serial=serial,
                    symbols=root / "libzero.so",
                    gdb_result=root / "gdb-result.txt",
                    gdb_skip_reason=None,
                ), [sys.executable, "-c", "import time; time.sleep(30)"])
            self.assertNotEqual(status, 0)
            self.assertTrue(timeout_marker.is_file())
            run_gdb.assert_not_called()

    def test_fail_envelope_after_deadline_does_not_attach(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=completion reason=test-fail trigger=guest image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.test.v1 begin\n"
                "test_result=fail\n"
                "zero.dump.test.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            timeout_marker = root / "timeout"
            gdb_result = root / "gdb-result.txt"
            with mock.patch("qemu_process._run_gdb") as run_gdb:
                qemu_process._run_interactive(argparse.Namespace(
                    timeout=0,
                    qmp=root / "missing-qmp.sock",
                    timeout_marker=timeout_marker,
                    log=root / "process.log",
                    serial=serial,
                    symbols=root / "libzero.so",
                    gdb_result=gdb_result,
                    gdb_skip_reason="port-in-use",
                ), [sys.executable, "-c", "import time; time.sleep(30)"])
            self.assertTrue(timeout_marker.is_file())
            self.assertFalse(gdb_result.exists())
            run_gdb.assert_not_called()

    def test_diagnostic_envelope_after_deadline_is_timeout(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=diagnostic reason=nmi-snapshot "
                "entry=architectural-nmi origin=unknown image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.diagnostic.v1 begin\n"
                "entry=architectural-nmi origin=unknown source=ist vector=0000000000000002 "
                "rip=0000000000000001 cs=0000000000000008 rflags=0000000000000002 "
                "rsp=0000000000001000\n"
                "zero.dump.diagnostic.v1 end\n"
                "zero.dump.stop.v1 targets=0000000000000000 acknowledgements=0000000000000000 "
                "stop_available=0000000000000001 delivery_failed=0000000000000000 status=complete\n"
                "zero.dump.ring.v1 begin status=ok encoding=hex commit_sequence=0000000000000000 "
                "total_bytes=0000000000000000 rotations=0000000000000000 "
                "available_bytes=0000000000000000 copied_bytes=0000000000000000\n"
                "zero.dump.ring.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                encoding="ascii",
            )
            timeout_marker = root / "timeout"
            gdb_result = root / "gdb-result.txt"
            qemu_process._run_interactive(argparse.Namespace(
                timeout=0,
                qmp=root / "missing-qmp.sock",
                timeout_marker=timeout_marker,
                log=root / "process.log",
                serial=serial,
                symbols=root / "libzero.so",
                gdb_result=gdb_result,
                gdb_skip_reason=None,
            ), [sys.executable, "-c", "import time; time.sleep(30)"])
            self.assertTrue(timeout_marker.is_file())
            self.assertFalse(gdb_result.exists())

    def test_interactive_reaps_descendants_after_parent_exit(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text("", encoding="ascii")
            child_pid = root / "child.pid"
            status = qemu_process._run_interactive(argparse.Namespace(
                timeout=5,
                qmp=root / "missing-qmp.sock",
                timeout_marker=root / "timeout",
                log=root / "process.log",
                serial=serial,
                symbols=None,
                gdb_result=None,
                gdb_skip_reason=None,
            ), [
                sys.executable, "-c",
                "import os, pathlib, signal, sys, time; pid=os.fork(); "
                "(pathlib.Path(sys.argv[1]).write_text(str(os.getpid())), "
                "signal.signal(signal.SIGTERM, signal.SIG_IGN), time.sleep(30)) "
                "if pid == 0 else None",
                str(child_pid),
            ])
            self.assertEqual(status, 0)
            deadline = time.monotonic() + 2
            while not child_pid.exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            self.assertTrue(child_pid.exists())
            pid = int(child_pid.read_text(encoding="ascii"))
            while Path(f"/proc/{pid}").exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            self.assertFalse(Path(f"/proc/{pid}").exists())

    def test_gdb_uses_the_calling_terminal(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_text(
                "zero.dump.envelope.v1 begin kind=completion reason=test-fail trigger=guest image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.test.v1 begin\n"
                "test_result=fail\n"
                "zero.dump.test.v1 end\n"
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
                "zero.dump.envelope.v1 begin kind=completion reason=test-fail trigger=guest image_base=1000000\n"
                "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
                "zero.dump.test.v1 begin\n"
                "test_result=fail\n"
                "zero.dump.test.v1 end\n"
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
