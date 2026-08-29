from __future__ import annotations

import sys
import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from dump_decode import decode_dump
import prepared_input
import production_runner
from prepare_model import ResourceIdentity
from production_runner import (
    COM2_PAYLOAD, MARKERS, _count_text, _validate_com2, _validate_completion,
    _capture_gdb_batch, _quiesce_live_vm, _validate_diagnostic_dump,
    _validate_failure_dump, _validate_vtd_messages,
)
from qmp import CommandOutcome, CommandResult, QmpError
from tools.scaffold.tests.test_dump_decode import (
    catalog_messages_dump, diagnostic_dump, dump, production_dump,
)


class ProductionRunnerTests(unittest.TestCase):
    def test_production_runner_requires_exactly_one_typed_or_manual_firmware(self) -> None:
        typed = object.__new__(prepared_input.PreparedInput)
        with self.assertRaisesRegex(ValueError, "mutually exclusive"):
            production_runner.run("qemu", None, Path("zero.efi"), "0" * 64, "generic")
        with self.assertRaisesRegex(ValueError, "mutually exclusive"):
            production_runner.run(
                "qemu", Path("OVMF.fd"), Path("zero.efi"), "0" * 64,
                "generic", prepared_firmware=typed,
            )

    def test_helper_verification_has_closed_typed_identity(self) -> None:
        value = {
            "schema": "scaffold.qemu-prepared-input-verification.v1",
            "preparation_record_identity": "a" * 64,
            "resource_identity": "zero+resource:v1/file/v1?sha256=" + "b" * 64 + "&size=1",
            "qemu_argv_identity": "c" * 64,
        }
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "verification.json"
            path.write_text(
                json.dumps(value, sort_keys=True, separators=(",", ":")) + "\n",
                encoding="ascii",
            )
            self.assertEqual(production_runner._read_helper_verification(path), value)

    def test_prepared_production_helper_uses_dual_fd_handoff(self) -> None:
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.firmware_fd = 17
        typed.record_fd = 18
        typed.record_identity = "a" * 64
        typed.resource_identity = ResourceIdentity("b" * 64, 1)
        helper, pass_fds = production_runner._prepared_qemu_helper(
            typed, qmp=Path("qmp"), qmp_journal=Path("qmp.jsonl"),
            attempt_uuid="attempt", attempt_journal=Path("attempt.jsonl"),
            serial=Path("serial"), timeout_marker=Path("timeout"),
            log=Path("qemu.log"), timeout_seconds=90,
            verification_result=Path("verification.json"),
            qemu=["qemu", "-drive", "if=pflash,file=/proc/self/fd/17"],
        )
        self.assertEqual(pass_fds, (17, 18))
        self.assertIn("--prepared-firmware-fd", helper)
        self.assertIn("--prepared-record-fd", helper)
        self.assertIn(typed.record_identity, helper)
        self.assertIn(typed.resource_identity.encode(), helper)

    def test_helper_termination_wait_covers_bounded_qemu_cleanup(self) -> None:
        process = mock.Mock()
        production_runner._terminate_helper(process)
        process.terminate.assert_called_once_with()
        process.wait.assert_called_once_with(
            timeout=production_runner.HELPER_TERMINATION_WAIT_SECONDS,
        )
        self.assertGreaterEqual(production_runner.HELPER_TERMINATION_WAIT_SECONDS, 10)

    def test_helper_termination_kill_wait_is_bounded(self) -> None:
        process = mock.Mock()
        process.wait.side_effect = [
            subprocess.TimeoutExpired("helper", 1),
            subprocess.TimeoutExpired("helper", 1),
        ]
        with self.assertRaisesRegex(RuntimeError, "did not exit after kill"):
            production_runner._terminate_helper(process)
        process.kill.assert_called_once_with()
        self.assertEqual(process.wait.call_args_list, [
            mock.call(timeout=production_runner.HELPER_TERMINATION_WAIT_SECONDS),
            mock.call(timeout=production_runner.HELPER_TERMINATION_WAIT_SECONDS),
        ])

    def test_helper_termination_reports_kill_failure(self) -> None:
        process = mock.Mock()
        process.wait.side_effect = subprocess.TimeoutExpired("helper", 1)
        process.kill.side_effect = OSError("kill failed")
        with self.assertRaisesRegex(OSError, "kill failed"):
            production_runner._terminate_helper(process)
        process.kill.assert_called_once_with()

    def test_interrupt_terminal_requires_successful_helper_cleanup(self) -> None:
        process = mock.Mock()
        process.poll.return_value = None
        process.returncode = None
        interrupt = KeyboardInterrupt()
        with tempfile.TemporaryDirectory() as directory:
            terminal = Path(directory) / "runner-terminal.txt"
            terminal.write_text(
                "qemu_status=unknown\nexit_reason=host-interrupt\n"
                "runner_exit_status=130\n",
                encoding="ascii",
            )
            with mock.patch(
                "production_runner._terminate_helper", side_effect=OSError("kill failed"),
            ):
                cleanup_error = production_runner._finalize_helper(
                    process, terminal, interrupt,
                )
            fields = dict(
                line.split("=", 1) for line in terminal.read_text().splitlines()
            )
        self.assertIsInstance(cleanup_error, OSError)
        self.assertEqual(fields["exit_reason"], "runner-error")
        self.assertEqual(fields["runner_exit_status"], "1")

    def test_interrupt_terminal_is_retained_after_successful_helper_cleanup(self) -> None:
        process = mock.Mock()
        process.poll.return_value = None
        process.returncode = 0
        interrupt = KeyboardInterrupt()
        with tempfile.TemporaryDirectory() as directory:
            terminal = Path(directory) / "runner-terminal.txt"
            with mock.patch("production_runner._terminate_helper"):
                cleanup_error = production_runner._finalize_helper(
                    process, terminal, interrupt,
                )
            fields = dict(
                line.split("=", 1) for line in terminal.read_text().splitlines()
            )
        self.assertIsNone(cleanup_error)
        self.assertEqual(fields["exit_reason"], "host-interrupt")
        self.assertEqual(fields["runner_exit_status"], "130")

    def test_closed_cleanup_failure_retains_primary_interrupt_as_cause(self) -> None:
        interrupt = KeyboardInterrupt()
        cleanup_error = OSError("kill failed")
        with self.assertRaisesRegex(RuntimeError, "helper cleanup failed") as raised:
            production_runner._raise_helper_cleanup_failure(
                cleanup_error, interrupt,
            )
        self.assertIs(raised.exception.__cause__, interrupt)

    def test_gdb_batch_collects_all_thread_registers(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            endpoint = root / "gdb.sock"
            endpoint.touch()
            output = (
                b"* 1 Thread 1.1 (CPU#0)\n"
                b"  2 Thread 1.2 (CPU#1)\n"
                b"Thread 1 (Thread 1.1):\nrax 0x1\n"
                b"Thread 2 (Thread 1.2):\nrax 0x2\n"
            )
            with mock.patch("production_runner.shutil.which", return_value="/usr/bin/gdb"), \
                    mock.patch(
                        "production_runner.subprocess.run",
                        return_value=subprocess.CompletedProcess([], 0, output),
                    ) as run_gdb:
                evidence = _capture_gdb_batch(endpoint, root, 2)
            self.assertEqual(evidence["gdb_batch_status"], "complete")
            self.assertEqual(evidence["gdb_batch_threads"], "2")
            argv = run_gdb.call_args.args[0]
            self.assertIn("--batch", argv)
            self.assertIn("thread apply all info registers", argv)

    def test_gdb_batch_timeout_preserves_partial_output(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            endpoint = root / "gdb.sock"
            endpoint.touch()
            timeout = subprocess.TimeoutExpired("gdb", 1, output=b"partial registers\n")
            with mock.patch("production_runner.shutil.which", return_value="/usr/bin/gdb"), \
                    mock.patch("production_runner.subprocess.run", side_effect=timeout):
                evidence = _capture_gdb_batch(endpoint, root, 2)
            self.assertEqual(evidence["gdb_batch_status"], "partial")
            self.assertEqual(evidence["gdb_batch_reason"], "timeout")
            self.assertIn(b"partial registers", (root / "gdb-batch.log").read_bytes())

    class FakeSession:
        def __init__(self, stop: CommandResult, status: CommandResult,
                     *, events: list[dict[str, object]] | None = None,
                     disconnect_after_stop: bool = False,
                     reconnect_fails: bool = False) -> None:
            self.stop_result = stop
            self.status_result = status
            self.events = events or []
            self.connected = True
            self.disconnect_after_stop = disconnect_after_stop
            self.reconnect_fails = reconnect_fails
            self.reconnected = False

        def stop(self, timeout: float | None = None) -> CommandResult:
            del timeout
            if self.disconnect_after_stop:
                self.connected = False
            return self.stop_result

        def reconnect(self, timeout: float | None = None) -> None:
            del timeout
            if self.reconnect_fails:
                raise QmpError("reconnect failed")
            self.connected = True
            self.reconnected = True

        def query_status(self, timeout: float | None = None) -> CommandResult:
            del timeout
            return self.status_result

    def test_live_stop_requires_paused_status_confirmation(self) -> None:
        session = self.FakeSession(
            CommandResult("stop", "stop-id", CommandOutcome.ACCEPTED, {}),
            CommandResult("query-status", "status-id", CommandOutcome.ACCEPTED,
                          {"status": "paused"}),
            events=[{"event": "STOP"}],
        )
        evidence = _quiesce_live_vm(session)  # type: ignore[arg-type]
        self.assertEqual(evidence["host_capture"], "post-event-quiescent")
        self.assertEqual(evidence["qmp_stop_event"], "observed")

    def test_live_stop_reconnects_after_unknown_without_replaying_stop(self) -> None:
        session = self.FakeSession(
            CommandResult("stop", "stop-id", CommandOutcome.UNKNOWN),
            CommandResult("query-status", "status-id", CommandOutcome.ACCEPTED,
                          {"status": "paused"}),
            disconnect_after_stop=True,
        )
        evidence = _quiesce_live_vm(session)  # type: ignore[arg-type]
        self.assertTrue(session.reconnected)
        self.assertEqual(evidence["qmp_stop_outcome"], "unknown")
        self.assertEqual(evidence["host_capture"], "post-event-quiescent")

    def test_live_stop_degrades_when_pause_cannot_be_confirmed(self) -> None:
        session = self.FakeSession(
            CommandResult("stop", "stop-id", CommandOutcome.UNKNOWN),
            CommandResult("query-status", "status-id", CommandOutcome.UNAVAILABLE),
            disconnect_after_stop=True, reconnect_fails=True,
        )
        evidence = _quiesce_live_vm(session)  # type: ignore[arg-type]
        self.assertEqual(evidence["host_capture"], "partial")
        self.assertEqual(evidence["qmp_status_command_id"], "unavailable")

    def test_completion_oracle_uses_typed_envelope_and_retained_ring(self) -> None:
        ring = _validate_completion(decode_dump(production_dump()), "generic")
        self.assertEqual(_count_text(ring, MARKERS["ready"]), 1)
        self.assertEqual(_count_text(ring, MARKERS["lifecycle"]), 1)

    def test_completion_oracle_rejects_wrong_profile(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "profile mismatch"):
            _validate_completion(decode_dump(production_dump()), "device-acceptance")

    def test_vtd_oracle_uses_capability_only_message_records(self) -> None:
        records = [
            (0x102, (64, 1, 1, 0)),
            (0x105, (1, 0, 1, 1)),
            (0x106, (3, 1, 1, 1)),
            (0x107, (1, 1, 0, 258)),
            (0x108, (0, 0, 0x1000, 0)),
            (0x109, (0, 0, 0, 0)),
        ]
        _validate_vtd_messages(decode_dump(catalog_messages_dump(records)), False)

    def test_vtd_oracle_uses_deny_all_receipt_records(self) -> None:
        records = [
            (0x102, (64, 1, 1, 0)),
            (0x105, (1, 0, 1, 1)),
            (0x106, (5, 5, 1, 2)),
            (0x107, (2, 1, 0, 258)),
            (0x108, (0, 0, 0x1000, 0)),
            (0x109, (0, 0, 0, 1)),
            (0x10a, (1, 1, 1, 1)),
            (0x10b, (1, 1, 1, 0)),
        ]
        decoded = decode_dump(catalog_messages_dump(records))
        _validate_vtd_messages(decoded, True)
        with self.assertRaisesRegex(RuntimeError, "lane mismatch"):
            _validate_vtd_messages(decoded, False)

    def test_com2_oracle_ignores_firmware_preamble(self) -> None:
        preamble = b"BdsDxe: starting firmware\n"
        _validate_com2(preamble, "generic")
        _validate_com2(preamble + COM2_PAYLOAD, "device-acceptance")

    def test_com2_oracle_rejects_guest_payload_mismatch(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "COM2 output mismatch"):
            _validate_com2(COM2_PAYLOAD.replace(b"uart-u4", b"uart-x4"),
                           "device-acceptance")

    def test_failure_oracle_identifies_organic_fatal_type(self) -> None:
        init_failure = decode_dump(dump().replace(
            b"kernel: example",
            b"panic: production init exited: status=1 reason=1",
        ))
        _validate_failure_dump(init_failure, "init-fail")
        kernel_failure = decode_dump(dump().replace(
            b"kernel: example",
            b"panic: production init: stage=smoke-injected-kernel-fatal errno=-5",
        ))
        _validate_failure_dump(kernel_failure, "kernel-fatal")
        # any organic panic satisfies the control-flow type check; precise
        # panic-text assertions are declared in toml conditions
        _validate_failure_dump(kernel_failure, "init-fail")
        with self.assertRaisesRegex(RuntimeError, "expected panic"):
            _validate_failure_dump(decode_dump(production_dump()), "init-fail")
        with self.assertRaisesRegex(RuntimeError, "unsupported production failure"):
            _validate_failure_dump(kernel_failure, "completion")

    def test_diagnostic_oracle_accepts_architectural_nmi_snapshot(self) -> None:
        ring = _validate_diagnostic_dump(decode_dump(diagnostic_dump()))
        self.assertIsInstance(ring, str)

    def test_diagnostic_oracle_rejects_wrong_classification(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "diagnostic snapshot"):
            _validate_diagnostic_dump(decode_dump(dump()))

    def test_diagnostic_oracle_rejects_completion_evidence(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "observed production-acceptance"):
            _validate_diagnostic_dump(decode_dump(production_dump()))
        completion_like = decode_dump(diagnostic_dump())
        completion_like["sections"] = completion_like["sections"] + [{
            "schema": "zero.dump.production.v1", "fields": {"profile": "generic"},
        }]
        with self.assertRaisesRegex(RuntimeError, "completion evidence"):
            _validate_diagnostic_dump(completion_like)

    def test_diagnostic_oracle_classification_is_toml_asserted(self) -> None:
        # the runner only identifies the snapshot type; precise origin/entry
        # classification is asserted by the deadline-nmi profile conditions
        snapshot = diagnostic_dump().replace(
            b"kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown",
            b"kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=qmp-injected",
        )
        ring = _validate_diagnostic_dump(decode_dump(snapshot))
        self.assertIsInstance(ring, str)
        with self.assertRaisesRegex(RuntimeError, "expected diagnostic snapshot"):
            _validate_diagnostic_dump(decode_dump(production_dump()))


if __name__ == "__main__":
    unittest.main()
