from __future__ import annotations

import hashlib
import json
import tempfile
import unittest
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from capture import (RECEIPT_REQUIRED, ReceiptError, _boot_nonce_from_dump,
                     _validate_gdb_batch_receipt, _validate_live_capture_receipt,
                     capture_evidence,
                     read_receipt, read_runner_receipt)
from dump_decode import decode_dump
from qmp import QmpError, QmpSession
from structured_kv import format_value


class ReceiptTests(unittest.TestCase):
    def test_gdb_batch_receipt_binds_register_log(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            log = root / "gdb-batch.log"
            log.write_bytes(b"all-vcpu registers\n")
            receipt = {
                "host_capture": "post-event-quiescent",
                "qemu_smp": "4",
                "gdb_batch_status": "complete",
                "gdb_batch_reason": "completed",
                "gdb_batch_exit_status": "0",
                "gdb_batch_threads": "4",
                "gdb_batch_sha256": hashlib.sha256(log.read_bytes()).hexdigest(),
            }
            _validate_gdb_batch_receipt(root, receipt)
            receipt["gdb_batch_sha256"] = "0" * 64
            with self.assertRaisesRegex(ReceiptError, "identity mismatch"):
                _validate_gdb_batch_receipt(root, receipt)

    def test_live_capture_receipt_requires_journal_confirmed_pause(self) -> None:
        receipt = {
            "host_capture": "post-event-quiescent",
            "qmp_stop_outcome": "accepted",
            "qmp_stop_command_id": "attempt-qmp-stop",
            "qmp_stop_event": "observed",
            "qmp_status_outcome": "accepted",
            "qmp_status_command_id": "attempt-qmp-status",
            "qmp_status": "paused",
        }
        evidence = {
            "diagnostic_outcome": None,
            "commands": {
                "attempt-qmp-stop": {"command": "stop", "outcome": "accepted",
                                     "value": {}},
                "attempt-qmp-status": {"command": "query-status",
                                       "outcome": "accepted",
                                       "value": {"status": "paused"}},
            },
            "events": ["STOP"],
        }
        _validate_live_capture_receipt(receipt, evidence)
        receipt["qmp_status"] = "running"
        with self.assertRaisesRegex(ReceiptError, "contradicts"):
            _validate_live_capture_receipt(receipt, evidence)

    def test_live_capture_receipt_accepts_fail_closed_unavailable(self) -> None:
        receipt = {
            "host_capture": "unavailable",
            "qmp_stop_outcome": "unavailable",
            "qmp_stop_command_id": "unavailable",
            "qmp_stop_event": "not-observed",
            "qmp_status_outcome": "unavailable",
            "qmp_status_command_id": "unavailable",
            "qmp_status": "unavailable",
        }
        _validate_live_capture_receipt(receipt, {
            "diagnostic_outcome": None, "commands": {}, "events": [],
        })

    def test_extracts_guest_boot_nonce(self) -> None:
        parsed = decode_dump(
            b"zero.dump.envelope.v1 begin kind=completion reason=test-pass trigger=guest\n"
            b"zero.dump.boot.v1 status=available source=rdrand "
            b"nonce=00112233445566778899aabbccddeeff\n"
            b"zero.dump.test.v1 begin\ntest_result=pass\n"
            b"zero.dump.test.v1 end\n"
            b"zero.dump.envelope.v1 end\n")
        self.assertEqual(_boot_nonce_from_dump(parsed), {
            "status": "observed", "source": "rdrand",
            "value": "00112233445566778899aabbccddeeff",
        })

    def test_nonce_uses_receipt_bound_serial_not_unrelated_evidence(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            evidence = root / "evidence"
            receipt = root / "receipt"
            result = root / "result"
            evidence.mkdir()
            receipt.mkdir()
            result.mkdir()
            self.write_uart_receipts(receipt)
            (receipt / "serial.log").write_bytes(b"receipt-bound serial\n")
            (evidence / "serial.log").write_bytes(
                b"zero.dump.envelope.v1 begin kind=completion reason=test-pass trigger=guest\n"
                b"zero.dump.boot.v1 status=available source=rdseed "
                b"nonce=00112233445566778899aabbccddeeff\n"
                b"zero.dump.test.v1 begin\ntest_result=pass\nzero.dump.test.v1 end\n"
                b"zero.dump.envelope.v1 end\n")
            captured = capture_evidence(
                evidence, result, exit_code=0, timed_out=False,
                run_id="test", profile="test", symbol_file=None,
                receipt_dir=receipt)
            self.assertEqual(captured["boot_nonce"]["status"], "not-observed")
            (receipt / "serial.log").unlink()
            second_result = root / "second-result"
            second_result.mkdir()
            captured = capture_evidence(
                evidence, second_result, exit_code=0, timed_out=False,
                run_id="test-missing", profile="test", symbol_file=None,
                receipt_dir=receipt)
            self.assertEqual(captured["boot_nonce"]["status"], "not-observed")

    def write_uart_receipts(self, root: Path, **terminal_overrides: str) -> None:
        receipt = {key: "value" for key in RECEIPT_REQUIRED["integration"]}
        payload = b"x"
        payload_digest = hashlib.sha256(payload).hexdigest()
        manifest = (
            "profile=active\niterations=1\nseed=7\n"
            "inject=[fatal-uart-busy]\nterminal_policy=exit\n"
            "payload_id=ring3-smoke-flat-v1\npayload_size=1\n"
            f"payload_sha256={payload_digest}\n"
        ).encode("ascii")
        receipt.update({
            "schema": "scaffold.runner.v1",
            "kind": "integration",
            "inject": ["fatal-uart-busy"],
            "profile": "active",
            "iterations": "1",
            "seed": "7",
            "terminal_policy": "exit",
            "payload_id": "ring3-smoke-flat-v1",
            "payload_size": "1",
            "payload_sha256": payload_digest,
            "manifest_source_sha256": hashlib.sha256(manifest).hexdigest(),
            "payload_source_sha256": payload_digest,
        })
        terminal = {
            "qemu_status": "9",
            "transport_schema": "scaffold.uart-transport.v1",
            "transport": "uart16550-com1",
            "transport_fault": "permanent-busy",
            "transport_outcome": "poll-budget-exhausted",
            "transport_source": "guest-latch-debug-exit",
            "terminal_envelope": "not-complete",
            "watchdog": "not-fired",
            "diagnostic_verdict": "no-pass",
            "exit_reason": "uart-failure-bounded",
            "runner_exit_status": "0",
        }
        terminal.update(terminal_overrides)
        (root / "runner-terminal.txt").write_text(
            "".join(f"{key}={value}\n" for key, value in terminal.items()),
            encoding="ascii",
        )
        (root / "active-manifest.mf").write_bytes(manifest)
        (root / "active-payload.bin").write_bytes(payload)
        receipt["manifest_sha256"] = hashlib.sha256(manifest).hexdigest()
        (root / "runner-receipt.txt").write_text(
            "".join(f"{key}={format_value(value)}\n" for key, value in receipt.items()),
            encoding="utf-8",
        )

    def test_production_receipt_requires_oracle_identity(self) -> None:
        self.assertIn("oracle", RECEIPT_REQUIRED["production"])
        self.assertIn("expected_outcome", RECEIPT_REQUIRED["production"])

    def test_rejects_duplicate_key(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("schema=one\nschema=two\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                read_receipt(path)

    def test_rejects_unknown_line_shape(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("not-a-record\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                read_receipt(path)

    def test_rejects_implicit_empty_value(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("inject=\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                read_receipt(path)

    def test_accepts_explicit_empty_array(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("inject=[]\n", encoding="utf-8")
            self.assertEqual(read_receipt(path), {"inject": []})

    def test_validates_uart_transport_receipt_bundle(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.write_uart_receipts(root)
            result = read_runner_receipt(root)
            self.assertEqual(result["terminal"]["diagnostic_verdict"], "no-pass")
            self.write_uart_receipts(root, watchdog="fired")
            with self.assertRaisesRegex(ReceiptError, "contradicts"):
                read_runner_receipt(root)

    def test_accepts_prepared_firmware_receipt_and_rejects_mixed_schema(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.write_uart_receipts(root)
            receipt_path = root / "runner-receipt.txt"
            receipt = read_receipt(receipt_path)
            receipt.pop("ovmf_path")
            receipt.pop("ovmf_sha256")
            receipt.update(
                firmware_owner="prepared-resource",
                firmware_identity=(
                    "zero+resource:v1/file/v1?" f"sha256={'a' * 64}&size=4096"
                ),
                firmware_preparation_identity="b" * 64,
                qemu_argv_identity="c" * 64,
            )
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            parsed = read_runner_receipt(root)["receipt"]
            self.assertEqual(parsed["firmware_owner"], "prepared-resource")
            self.assertNotIn("ovmf_path", parsed)

            receipt["ovmf_path"] = "OVMF.fd"
            receipt["ovmf_sha256"] = "c" * 64
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "mixes manual and prepared"):
                read_runner_receipt(root)

    def test_accepts_prepared_production_receipt_without_ovmf_path(self) -> None:
        receipt = {
            "schema": "scaffold.runner.v1", "kind": "production",
            "run_spec_identity": "run", "artifact_set_identity": "artifacts",
            "build_identity": "build", "qemu_path": "qemu",
            "profile": "generic", "oracle": "capability-only",
            "ovmf_sha256": "a" * 64, "efi_path": "zero.efi",
            "efi_sha256": "b" * 64, "private_esp_efi": "bootx64.efi",
            "private_esp_sha256": "b" * 64, "qemu_version": "version",
            "qemu_accel": "tcg", "qemu_cpu": "max", "qemu_smp": "4",
            "timeout_seconds": "60", "expected_outcome": "pass",
            "firmware_owner": "prepared-resource",
            "firmware_identity": (
                "zero+resource:v1/file/v1?" f"sha256={'a' * 64}&size=4096"
            ),
            "firmware_preparation_identity": "c" * 64,
            "qemu_argv_identity": "d" * 64,
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "runner-receipt.txt").write_text(
                "".join(f"{key}={format_value(value)}\n" for key, value in receipt.items()),
                encoding="utf-8",
            )
            (root / "runner-terminal.txt").write_text(
                "qemu_status=0\nexit_reason=root-main-thread-exit\nrunner_exit_status=0\n",
                encoding="ascii",
            )
            parsed = read_runner_receipt(root)["receipt"]
        self.assertEqual(parsed["firmware_owner"], "prepared-resource")
        self.assertNotIn("ovmf_path", parsed)

    def test_rejects_retained_payload_and_source_identity_mismatch(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.write_uart_receipts(root)
            (root / "active-payload.bin").write_bytes(b"tampered")
            with self.assertRaisesRegex(ReceiptError, "payload identity"):
                read_runner_receipt(root)
            self.write_uart_receipts(root)
            receipt_path = root / "runner-receipt.txt"
            receipt = read_receipt(receipt_path)
            receipt["manifest_source_sha256"] = "0" * 64
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "contradicts"):
                read_runner_receipt(root)

    def test_validates_optional_qmp_journal_binding(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.write_uart_receipts(root)
            journal = root / "qmp.jsonl"
            records = [
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 1, "record": "connection"},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 2, "record": "greeting", "message": {"QMP": {}}},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 3, "record": "command", "command": "quit",
                 "id": "attempt-qmp-1",
                 "request": {"execute": "quit", "id": "attempt-qmp-1"}},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 4, "record": "response", "command": "quit",
                 "id": "attempt-qmp-1", "outcome": "accepted",
                 "message": {"return": {}, "id": "attempt-qmp-1"}},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 5, "record": "disconnect"},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 6, "record": "connection"},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 7, "record": "greeting", "message": {"QMP": {}}},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 8, "record": "command", "command": "query-status",
                 "id": "attempt-qmp-2",
                 "request": {"execute": "query-status", "id": "attempt-qmp-2"}},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                 "sequence": 9, "record": "response", "command": "query-status",
                 "id": "attempt-qmp-2", "outcome": "accepted",
                 "message": {"return": {"status": "running"},
                             "id": "attempt-qmp-2"}},
            ]
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in records), encoding="ascii")
            receipt_path = root / "runner-receipt.txt"
            receipt = read_receipt(receipt_path)
            receipt.update(
                qmp_journal_schema="scaffold.qmp-journal.v1",
                qmp_journal_sha256=hashlib.sha256(journal.read_bytes()).hexdigest(),
            )
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            self.assertEqual(read_runner_receipt(root)["receipt"]["qmp_journal_schema"],
                             "scaffold.qmp-journal.v1")
            response_message = records[3].pop("message")
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in records), encoding="ascii")
            receipt["qmp_journal_sha256"] = hashlib.sha256(journal.read_bytes()).hexdigest()
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "accepted response"):
                read_runner_receipt(root)
            records[3]["message"] = response_message
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in records), encoding="ascii")
            receipt["qmp_journal_sha256"] = "0" * 64
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "identity mismatch"):
                read_runner_receipt(root)
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in records[:-1]), encoding="ascii")
            receipt["qmp_journal_sha256"] = hashlib.sha256(journal.read_bytes()).hexdigest()
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "incomplete command"):
                read_runner_receipt(root)
            failure_records = records[:-1] + [{
                "schema": "scaffold.qmp-journal.v1", "attempt_id": "attempt",
                "sequence": 9, "record": "error", "command": "query-status",
                "command_id": "attempt-qmp-2", "outcome": "unknown",
                "error": "connection closed",
            }]
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in failure_records), encoding="ascii")
            receipt["qmp_journal_sha256"] = hashlib.sha256(journal.read_bytes()).hexdigest()
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            read_runner_receipt(root)

    def test_accepts_qmp_unavailable_journal(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.write_uart_receipts(root)
            journal = root / "qmp.jsonl"
            with self.assertRaises(QmpError):
                QmpSession(root / "missing.sock", timeout=0.02,
                           retry_interval=0.005, journal_path=journal).connect()
            receipt_path = root / "runner-receipt.txt"
            receipt = read_receipt(receipt_path)
            receipt.update(
                qmp_journal_schema="scaffold.qmp-journal.v1",
                qmp_journal_sha256=hashlib.sha256(journal.read_bytes()).hexdigest(),
            )
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            read_runner_receipt(root)

    def test_validates_attempt_journal_binding(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.write_uart_receipts(root)
            attempt_uuid = "12345678-1234-4234-8234-123456789abc"
            records = [
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 1,
                 "record": "attempt-created",
                 "build_identity": "value",
                 "artifact_set_identity": "value",
                 "run_spec_identity": "value",
                 "boot_nonce": {"status": "not-observed"},
                 "diagnostic_token": {"status": "not-issued"}},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 2,
                 "record": "runner-prepared",
                 "qemu_path": "value",
                 "qemu_resolved_path": "/usr/bin/qemu",
                 "qemu_argv_sha256": "a" * 64,
                 "qmp_socket": "/tmp/qmp.sock",
                 "serial": {"status": "unobserved"}},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 3,
                 "record": "qemu-started",
                 "qemu_process": {
                     "status": "observed", "pid": 1, "proc_start_ticks": 1,
                     "host_boot_id": "12345678-1234-4234-8234-123456789abc",
                     "executable_path": "/usr/bin/qemu", "executable_device": 1,
                     "executable_inode": 2, "argv_sha256": "a" * 64,
                 },
                 "serial": {"status": "unobserved"}},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 4,
                 "record": "terminal-observed", "qemu_status": 9,
                 "serial": {"status": "unobserved"}},
            ]
            journal = root / "attempt.jsonl"
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in records), encoding="ascii")
            receipt_path = root / "runner-receipt.txt"
            receipt = read_receipt(receipt_path)
            receipt.update(
                attempt_uuid=attempt_uuid,
                attempt_journal_schema="scaffold.attempt-journal.v1",
                attempt_journal_sha256=hashlib.sha256(journal.read_bytes()).hexdigest(),
            )
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            read_runner_receipt(root)
            receipt["attempt_uuid"] = "not-a-uuid"
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "attempt UUID"):
                read_runner_receipt(root)
            receipt["attempt_uuid"] = attempt_uuid
            reordered = [records[0], records[2], records[1], records[3]]
            for sequence, record in enumerate(reordered, 1):
                record["sequence"] = sequence
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in reordered), encoding="ascii")
            receipt["attempt_journal_sha256"] = hashlib.sha256(
                journal.read_bytes()).hexdigest()
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "lifecycle ordering"):
                read_runner_receipt(root)
            for sequence, record in enumerate(records, 1):
                record["sequence"] = sequence
            journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in records), encoding="ascii")
            receipt["attempt_journal_sha256"] = hashlib.sha256(
                journal.read_bytes()).hexdigest()
            receipt["attempt_uuid"] = "aaaaaaaa-1234-4234-8234-123456789abc"
            receipt_path.write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "attempt journal is malformed"):
                read_runner_receipt(root)

    def test_correlates_durable_diagnostic_intent_with_qmp_and_serial(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.write_uart_receipts(root)
            serial_path = root / "serial.log"
            prefix = b"before"
            serial_path.write_bytes(prefix + b"zero.dump.envelope.v1 begin\n")
            serial_stat = serial_path.stat()
            serial_at_intent = {
                "status": "observed", "path": str(serial_path),
                "device": serial_stat.st_dev, "inode": serial_stat.st_ino,
                "offset": len(prefix),
            }
            serial_terminal = {
                **serial_at_intent, "offset": serial_stat.st_size,
                "sha256": hashlib.sha256(serial_path.read_bytes()).hexdigest(),
            }
            attempt_uuid = "12345678-1234-4234-8234-123456789abc"
            token = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"
            command_id = f"{attempt_uuid}-qmp-11111111111111111111111111111111"
            socket_path = "/tmp/qmp.sock"
            attempt_records = [
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 1,
                 "record": "attempt-created", "build_identity": "value",
                 "artifact_set_identity": "value", "run_spec_identity": "value",
                 "boot_nonce": {"status": "not-observed"},
                 "diagnostic_token": {"status": "not-issued"}},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 2,
                 "record": "runner-prepared", "qemu_path": "value",
                 "qemu_resolved_path": "/usr/bin/qemu", "qemu_argv_sha256": "a" * 64,
                 "qmp_socket": socket_path, "serial": {**serial_at_intent, "offset": 0}},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 3,
                 "record": "qemu-started", "qemu_process": {
                     "status": "observed", "pid": 1, "proc_start_ticks": 1,
                     "host_boot_id": attempt_uuid, "executable_path": "/usr/bin/qemu",
                     "executable_device": 1, "executable_inode": 2,
                     "argv_sha256": "a" * 64},
                 "serial": {**serial_at_intent, "offset": 0}},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 4,
                 "record": "qmp-socket-observed", "socket": socket_path,
                 "socket_device": 10, "socket_inode": 20,
                 "peer_pid": 1, "peer_uid": 1000, "peer_gid": 1000},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 5,
                 "record": "diagnostic-intent", "action": "qmp-inject-nmi",
                 "diagnostic_token": token, "qmp_command_id": command_id,
                 "serial": serial_at_intent},
                {"schema": "scaffold.attempt-journal.v1",
                 "attempt_uuid": attempt_uuid, "sequence": 6,
                 "record": "terminal-observed", "qemu_status": 9,
                 "serial": serial_terminal},
            ]
            qmp_records = [
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": attempt_uuid,
                 "sequence": 1, "record": "connection", "socket": socket_path,
                 "socket_device": 10, "socket_inode": 20,
                 "peer_pid": 1, "peer_uid": 1000, "peer_gid": 1000},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": attempt_uuid,
                 "sequence": 2, "record": "greeting", "message": {"QMP": {}}},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": attempt_uuid,
                 "sequence": 3, "record": "command", "command": "inject-nmi",
                 "id": command_id, "request": {"execute": "inject-nmi", "id": command_id},
                 "diagnostic_token": token, "serial": serial_at_intent},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": attempt_uuid,
                 "sequence": 4, "record": "response", "command": "inject-nmi",
                 "id": command_id, "outcome": "accepted",
                 "message": {"return": {}, "id": command_id}},
                {"schema": "scaffold.qmp-journal.v1", "attempt_id": attempt_uuid,
                 "sequence": 5, "record": "disconnect"},
            ]
            attempt_journal = root / "attempt.jsonl"
            qmp_journal = root / "qmp.jsonl"
            attempt_journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in attempt_records), encoding="ascii")
            qmp_journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in qmp_records), encoding="ascii")
            receipt_path = root / "runner-receipt.txt"
            receipt = read_receipt(receipt_path)
            receipt.update(
                attempt_uuid=attempt_uuid,
                attempt_journal_schema="scaffold.attempt-journal.v1",
                attempt_journal_sha256=hashlib.sha256(attempt_journal.read_bytes()).hexdigest(),
                qmp_journal_schema="scaffold.qmp-journal.v1",
                qmp_journal_sha256=hashlib.sha256(qmp_journal.read_bytes()).hexdigest(),
            )
            receipt_path.write_text("".join(
                f"{key}={format_value(value)}\n" for key, value in receipt.items()),
                encoding="utf-8")
            diagnostic = read_runner_receipt(root)["diagnostic_intent"]
            self.assertEqual(diagnostic["correlation"], "qmp-associated")
            self.assertEqual(
                diagnostic["ordering"], "at-or-after-pre-command-observation")
            qmp_records[2]["diagnostic_token"] = "ffffffff-ffff-4fff-8fff-ffffffffffff"
            qmp_journal.write_text("".join(
                json.dumps(record, sort_keys=True, separators=(",", ":")) + "\n"
                for record in qmp_records), encoding="ascii")
            receipt["qmp_journal_sha256"] = hashlib.sha256(qmp_journal.read_bytes()).hexdigest()
            receipt_path.write_text("".join(
                f"{key}={format_value(value)}\n" for key, value in receipt.items()),
                encoding="utf-8")
            with self.assertRaisesRegex(ReceiptError, "no matching diagnostic intent"):
                read_runner_receipt(root)

    def test_receipt_timeout_sets_capture_timeout(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            evidence = root / "evidence"
            result = root / "result"
            receipt_dir = root / "receipt"
            evidence.mkdir()
            result.mkdir()
            receipt_dir.mkdir()
            receipt = {key: "value" for key in RECEIPT_REQUIRED["production"]}
            receipt.update(schema="scaffold.runner.v1", kind="production",
                           expected_outcome="pass")
            (receipt_dir / "runner-receipt.txt").write_text(
                "".join(f"{key}={format_value(value)}\n"
                        for key, value in receipt.items()), encoding="utf-8")
            (receipt_dir / "runner-terminal.txt").write_text(
                "qemu_status=unknown\nexit_reason=timeout\nrunner_exit_status=1\n",
                encoding="ascii")
            capture = capture_evidence(
                evidence, result, exit_code=1, timed_out=False, run_id="test",
                profile="production", symbol_file=None, receipt_dir=receipt_dir)
            self.assertTrue(capture["runner_timed_out"])


if __name__ == "__main__":
    unittest.main()
