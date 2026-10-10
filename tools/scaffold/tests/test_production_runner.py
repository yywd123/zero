from __future__ import annotations

import sys
import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from dump_decode import DumpDecodeError, decode_dump
import common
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
from tools.scaffold.tests.test_root_terminal import root_terminal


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
        with self.assertRaisesRegex(RuntimeError, "coverage unknown"):
            _validate_completion(decode_dump(root_terminal()), "generic")

    def test_completion_oracle_rejects_wrong_profile(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "coverage unknown"):
            _validate_completion(decode_dump(root_terminal()), "device-acceptance")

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

    def test_root_bundle_fixture_selection_is_closed(self) -> None:
        self.assertTrue(hasattr(production_runner, "prepare_root_bundle_fixture"))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source.bnd"
            source.write_bytes(b"ZEROBOOTINDEXEXP" + bytes(144))
            self.assertIsNone(production_runner.prepare_root_bundle_fixture(
                "missing", source, root / "fixtures"))
            bad = production_runner.prepare_root_bundle_fixture("invalid", source, root / "fixtures")
            self.assertEqual(bad.read_bytes()[1:], source.read_bytes()[1:])
            self.assertNotEqual(bad.read_bytes()[0], source.read_bytes()[0])
            oversized = production_runner.prepare_root_bundle_fixture("oversize", source, root / "fixtures")
            self.assertEqual(oversized.stat().st_size, 512 * 1024 + 1)
            with self.assertRaisesRegex(ValueError, "unknown root bundle fixture"):
                production_runner.prepare_root_bundle_fixture("anything", source, root)

    def test_bundle_tail_fixture_changes_only_one_opaque_byte(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("bundle-tail", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("bundle-tail-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            a, b = good.read_bytes(), bad.read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([i for i in range(len(a)) if a[i] != b[i]], [len(a) - 1])
            self.assertEqual((root / "good/layout.elf").read_bytes(), (root / "bad/layout.elf").read_bytes())
            payload = (root / "good/ring3.bin").read_bytes()
            self.assertTrue(a.endswith(payload))
            self.assertGreater(len(a), 4096)
            self.assertEqual(struct.unpack_from("<Q", a, 24)[0], len(a))

    def test_bundle_tail_launch_preserves_real_payload(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("bundle-tail-launch", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("bundle-tail-launch-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            payload = (root / "good/ring3.bin").read_bytes()
            self.assertEqual(payload, (root / "bad/ring3.bin").read_bytes())
            self.assertTrue(good.read_bytes().endswith(payload))
            self.assertTrue(bad.read_bytes().endswith(payload))
            self.assertNotEqual((root / "good/layout.elf").read_bytes(), (root / "bad/layout.elf").read_bytes())
            self.assertTrue((root / "good/tail_launch.o").is_file())

    def test_external_supervisor_fixture_preserves_payload_and_supervisor(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("supervisor-launch", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("supervisor-launch-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            tail = (root / "good/ring3.bin").read_bytes()
            self.assertEqual(tail, (root / "bad/ring3.bin").read_bytes())
            code_size, payload_size = struct.unpack_from("<QQ", tail)
            self.assertEqual(len(tail), 16 + code_size + payload_size)
            self.assertEqual(tail[16:16 + code_size], (root / "good/supervisor/supervisor.bin").read_bytes())
            self.assertEqual(tail[16 + code_size:], (root / "good/payload.bin").read_bytes())
            self.assertTrue(good.read_bytes().endswith(tail))
            self.assertTrue(bad.read_bytes().endswith(tail))
            self.assertNotEqual((root / "good/layout.elf").read_bytes(), (root / "bad/layout.elf").read_bytes())
            domain_bad = production_runner.prepare_root_bundle_fixture("supervisor-launch-domain-bad", root / "unused", root / "domain-bad")
            assert domain_bad is not None
            self.assertEqual(tail, (root / "domain-bad/ring3.bin").read_bytes())
            self.assertTrue(domain_bad.read_bytes().endswith(tail))
            self.assertNotEqual((root / "good/layout.elf").read_bytes(), (root / "domain-bad/layout.elf").read_bytes())

    def test_external_supervisor_topology_preserves_environment(self) -> None:
        import tomllib
        config = tomllib.loads((production_runner.common.REPO_ROOT / "scaffold.toml").read_text())
        one = dict(config["debug"]["root-supervisor-launch"]["environment"])
        two = dict(config["debug"]["root-supervisor-launch-smp2"]["environment"])
        self.assertEqual(one.pop("ZERO_QEMU_SMP"), "1")
        self.assertEqual(two.pop("ZERO_QEMU_SMP"), "2")
        self.assertEqual(one, two)

    def test_process_wait_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("process-wait", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("process-wait-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_futex_abi_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("futex-abi", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("futex-abi-bad", root / "unused", root / "bad")
            self.assertIsNotNone(good)
            self.assertIsNotNone(bad)
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_futex_argument_width_fixture_only_changes_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("futex-abi", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("futex-argument-width-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])
            good_elf = (root / "good/layout.elf").read_bytes()
            bad_elf = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(good_elf), len(bad_elf))
            self.assertEqual([(a, b) for a, b in zip(good_elf, bad_elf) if a != b], [(0x95, 0x94)])

    def test_futex_token_rights_fixture_only_changes_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("futex-abi", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("futex-token-rights-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])
            good_elf = (root / "good/layout.elf").read_bytes()
            bad_elf = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(good_elf), len(bad_elf))
            self.assertEqual([(a, b) for a, b in zip(good_elf, bad_elf) if a != b], [(0x95, 0x94)])

    def test_user_copy_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("user-copy", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("user-copy-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])
            good_elf = (root / "good/layout.elf").read_bytes()
            bad_elf = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(good_elf), len(bad_elf))
            self.assertEqual([(a, b) for a, b in zip(good_elf, bad_elf) if a != b], [(0x95, 0x94)])

    def test_thread_context_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("thread-context", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("thread-context-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_common_abi_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("common-abi", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("common-abi-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_unallocated_syscalls_fixture_has_single_bad_comparison(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("common-abi", root / "unused", root / "good")
            try:
                bad = production_runner.prepare_root_bundle_fixture("common-unallocated-bad", root / "unused", root / "bad")
            except ValueError as error:
                self.fail(str(error))
            assert good is not None and bad is not None
            good_elf = (good.parent / "layout.elf").read_bytes()
            bad_elf = (bad.parent / "layout.elf").read_bytes()
            self.assertEqual(len(good_elf), len(bad_elf))
            differences = [(a, b) for a, b in zip(good_elf, bad_elf) if a != b]
            self.assertEqual(differences, [(0x95, 0x94)])
            smoke = (common.REPO_ROOT / "src/arch/x86_64/bin/integration/common/ring3_smoke.nasm").read_text()
            self.assertNotIn("LOCAL_SYSCALL_", smoke)
            self.assertNotIn("0x7fffffff", smoke)

    def test_common_register_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("common-abi", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("common-register-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_waitset_timeout_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("waitset-timeout", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("waitset-timeout-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_waitset_abi_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("waitset-abi", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("waitset-abi-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_call_completion_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with self.assertRaises(ValueError):
                production_runner.prepare_root_bundle_fixture("unknown-call-fixture", root / "unused", root / "unknown")
            good = production_runner.prepare_root_bundle_fixture("call-completion", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("call-completion-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_endpoint_nonblocking_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("endpoint-nonblocking", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("endpoint-nonblocking-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_endpoint_wake_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("endpoint-wake", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("endpoint-wake-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_endpoint_cancel_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("endpoint-wake", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("endpoint-wake-cancel-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_endpoint_shutdown_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("endpoint-wake", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("endpoint-wake-shutdown-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_endpoint_owner_exit_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("endpoint-owner-exit", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("endpoint-owner-exit-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_endpoint_owner_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("endpoint-owner", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("endpoint-owner-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_endpoint_wait_fixtures_only_change_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("endpoint-wait", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("endpoint-wait-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_process_inspect_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("process-inspect", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("process-inspect-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_process_inspect_operation_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("process-inspect", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("process-inspect-operation-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_process_inspect_cookie_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("process-inspect", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("process-inspect-cookie-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_thread_lifecycle_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("thread-lifecycle", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("thread-lifecycle-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_thread_pointer_fixture_only_changes_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            artifacts = []
            for kind, bad in (("thread-lifecycle", False), ("thread-lifecycle-pointer-bad", True)):
                with mock.patch.object(production_runner.subprocess, "run", wraps=subprocess.run) as run:
                    target = production_runner.prepare_root_bundle_fixture(kind, root / "unused", root / kind)
                self.assertEqual(target, root / kind / "root.bnd")
                commands = [call.args[0] for call in run.call_args_list]
                self.assertIn(str(production_runner.common.REPO_ROOT / "user/integration/root_bundle/thread_lifecycle.c"), commands[0])
                self.assertEqual("-DZERO_THREAD_POINTER_BAD_EXPECTATION=1" in commands[0], bad)
                self.assertNotIn("-DZERO_THREAD_REQUEST_BAD_EXPECTATION=1", commands[0])
                self.assertFalse(any("make" in argv or any("QEMU_" in word for word in argv)
                                     for argv in commands))
                assert target is not None
                artifacts.append(target.read_bytes())
            self.assertNotEqual(artifacts[0], artifacts[1])
            self.assertEqual(struct.unpack_from("<Q", artifacts[0], 32)[0],
                             struct.unpack_from("<Q", artifacts[1], 32)[0])

    def test_thread_request_fixture_only_changes_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            artifacts = []
            for kind, bad in (("thread-lifecycle", False), ("thread-lifecycle-request-bad", True)):
                with mock.patch.object(production_runner.subprocess, "run", wraps=subprocess.run) as run:
                    target = production_runner.prepare_root_bundle_fixture(kind, root / "unused", root / kind)
                self.assertEqual(target, root / kind / "root.bnd")
                commands = [call.args[0] for call in run.call_args_list]
                self.assertIn(str(production_runner.common.REPO_ROOT / "user/integration/root_bundle/thread_lifecycle.c"), commands[0])
                self.assertEqual("-DZERO_THREAD_REQUEST_BAD_EXPECTATION=1" in commands[0], bad)
                self.assertNotIn("-DZERO_THREAD_LIFECYCLE_BAD_EXPECTATION=1", commands[0])
                self.assertFalse(any("make" in argv or any("QEMU_" in word for word in argv)
                                     for argv in commands))
                assert target is not None
                artifacts.append(target.read_bytes())
            self.assertNotEqual(artifacts[0], artifacts[1])
            self.assertEqual(struct.unpack_from("<Q", artifacts[0], 32)[0],
                             struct.unpack_from("<Q", artifacts[1], 32)[0])

    def test_cap_quota_move_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("cap-quota-move", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("cap-quota-move-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_user_fault_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("user-fault", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("user-fault-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_process_inspect_rx_copyout_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("process-inspect", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("process-inspect-rx-copyout-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x95, 0x94)])

    def test_user_self_protect_stack_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("user-fault", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("user-self-protect-stack-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x95, 0x94)])

    def test_user_self_unmap_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("user-fault", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("user-self-unmap-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x95, 0x94)])

    def test_user_nx_stack_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("user-fault", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("user-nx-stack-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x95, 0x94)])

    def test_user_seal_protect_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("user-fault", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("user-seal-protect-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x95, 0x94)])

    def test_user_sealed_write_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("user-fault", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("user-sealed-write-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x95, 0x94)])

    def test_process_inspect_copyout_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("process-inspect", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("process-inspect-copyout-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_cap_quota_target_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("cap-quota-move", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("cap-quota-target-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x75, 0x74)])
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_cap_quota_close_fixture_only_changes_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("cap-quota-move", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("cap-quota-move-close-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_cap_transfer_use_fixture_only_changes_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("cap-transfer", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("cap-transfer-use-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_cap_transfer_content_fixture_only_changes_external_member(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("cap-transfer", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("cap-transfer-content-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            a = (root / "good/layout.elf").read_bytes()
            b = (root / "bad/layout.elf").read_bytes()
            self.assertEqual(len(a), len(b))
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y], [(0x75, 0x74)])
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())

    def test_cap_transfer_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("cap-transfer", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("cap-transfer-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_memory_object_fixtures_only_change_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("memory-object", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("memory-object-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_memory_validation_fixture_only_changes_external_member(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            good = production_runner.prepare_root_bundle_fixture("memory-object", root / "unused", root / "good")
            bad = production_runner.prepare_root_bundle_fixture("memory-object-validation-bad", root / "unused", root / "bad")
            assert good is not None and bad is not None
            self.assertNotEqual(good.read_bytes(), bad.read_bytes())
            self.assertEqual(struct.unpack_from("<Q", good.read_bytes(), 32)[0],
                             struct.unpack_from("<Q", bad.read_bytes(), 32)[0])

    def test_root_layout_fixtures_have_distinct_verified_va(self) -> None:
        import struct
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for kind, entry, data in (("layout", 0x1000000, 0x1800000),
                                      ("layout-alternate", 0x2400000, 0x2800000)):
                artifact = production_runner.prepare_root_bundle_fixture(kind, root / "unused", root / kind)
                self.assertIsNotNone(artifact)
                wire = artifact.read_bytes()
                self.assertEqual(struct.unpack_from("<Q", wire, 32)[0], entry)
                self.assertEqual(struct.unpack_from("<Q", wire, 136)[0], data)
                self.assertEqual(struct.unpack_from("<Q", wire, 24)[0], len(wire))

    def test_root_layout_verdict_after_decode_does_not_use_ring_markers(self) -> None:
        completion = decode_dump(root_terminal())
        self.assertIn("root-layout", production_runner.EXPECTED_OUTCOMES)
        with self.assertRaisesRegex(RuntimeError, "coverage unknown"):
            production_runner._validate_root_layout_completion(completion, "generic")
        with self.assertRaisesRegex(RuntimeError, "terminal failure"):
            production_runner._validate_root_layout_completion(decode_dump(dump()), "generic")
        with self.assertRaisesRegex(RuntimeError, "coverage unknown"):
            production_runner._validate_root_layout_completion(completion, "device-acceptance")

    def test_root_layout_raw_decode_still_requires_readable_ring(self) -> None:
        import re
        raw = re.sub(rb"zero\.dump\.ring\.v1 begin[^\n]*\n.*?zero\.dump\.ring\.v1 end[^\n]*\n?",
                     b"", production_dump(), flags=re.S)
        self.assertNotEqual(raw, production_dump())
        with self.assertRaises(DumpDecodeError):
            decode_dump(raw)

    def test_isolation_reject_is_exact_and_distinct_from_root_exit(self) -> None:
        rejection = decode_dump(dump().replace(
            b"kernel: example", b"panic: production init: stage=source-isolation errno=-95"))
        try:
            _validate_failure_dump(rejection, "isolation-reject")
        except RuntimeError as error:
            self.fail(f"exact bootstrap isolation rejection must be accepted: {error}")
        for record in (b"panic: production init: stage=source-isolation errno=-9",
                       b"panic: production init: stage=source-isolation errno=-950",
                       b"panic: production init: stage=other errno=-95"):
            with self.subTest(record=record), self.assertRaises(RuntimeError):
                _validate_failure_dump(decode_dump(dump().replace(b"kernel: example", record)),
                                       "isolation-reject")
        with self.assertRaises(RuntimeError):
            _validate_failure_dump(decode_dump(root_terminal()), "isolation-reject")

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
        with self.assertRaisesRegex(RuntimeError, "expected fatal/panic"):
            _validate_failure_dump(decode_dump(root_terminal()), "init-fail")
        with self.assertRaisesRegex(RuntimeError, "unsupported production failure"):
            _validate_failure_dump(kernel_failure, "completion")

    def test_diagnostic_oracle_accepts_architectural_nmi_snapshot(self) -> None:
        ring = _validate_diagnostic_dump(decode_dump(diagnostic_dump()))
        self.assertIsInstance(ring, str)

    def test_diagnostic_oracle_rejects_wrong_classification(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "diagnostic/nmi-snapshot"):
            _validate_diagnostic_dump(decode_dump(dump()))

    def test_diagnostic_oracle_rejects_completion_evidence(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "observed termination/root-main-thread-exit"):
            _validate_diagnostic_dump(decode_dump(root_terminal()))
        completion_like = decode_dump(diagnostic_dump())
        completion_like["sections"] = completion_like["sections"] + [{
            "schema": "zero.dump.root-terminal.experimental", "fields": {},
        }]
        with self.assertRaisesRegex(RuntimeError, "completion evidence"):
            _validate_diagnostic_dump(completion_like)

    def test_diagnostic_oracle_requires_strict_envelope_classification(self) -> None:
        snapshot = diagnostic_dump().replace(
            b"kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=unknown",
            b"kind=diagnostic reason=nmi-snapshot entry=architectural-nmi origin=qmp-injected",
        )
        with self.assertRaisesRegex(DumpDecodeError, "origin=unknown"):
            decode_dump(snapshot)
        with self.assertRaisesRegex(RuntimeError, "diagnostic/nmi-snapshot"):
            _validate_diagnostic_dump(decode_dump(root_terminal()))


if __name__ == "__main__":
    unittest.main()
