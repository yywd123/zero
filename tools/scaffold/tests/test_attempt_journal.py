from __future__ import annotations

import json
import sys
import tempfile
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from attempt_journal import AttemptJournal, AttemptJournalError, stream_identity


class AttemptJournalTests(unittest.TestCase):
    def test_canonical_append_and_concurrent_sequence(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "attempt.jsonl"
            journal = AttemptJournal.create(
                path, boot_nonce={"status": "not-observed"},
                diagnostic_token={"status": "not-issued"})
            threads = [
                threading.Thread(target=journal.append,
                                 args=("runner-prepared",), kwargs={"worker": index})
                for index in range(8)
            ]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join()
            lines = path.read_text(encoding="ascii").splitlines()
            records = [json.loads(line) for line in lines]
            self.assertEqual([record["sequence"] for record in records],
                             list(range(1, 10)))
            self.assertTrue(all(
                line == json.dumps(record, sort_keys=True, separators=(",", ":"))
                for line, record in zip(lines, records)))

    def test_rejects_noncanonical_uuid_and_existing_corruption(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "attempt.jsonl"
            with self.assertRaises(AttemptJournalError):
                AttemptJournal(path, "not-a-uuid")
            journal = AttemptJournal.create(path)
            path.write_text("{}\n", encoding="ascii")
            with self.assertRaisesRegex(AttemptJournalError, "contract mismatch"):
                journal.append("runner-prepared")

    def test_stream_identity_tracks_offset_and_hash(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            self.assertEqual(stream_identity(path)["status"], "unobserved")
            path.write_bytes(b"abc")
            identity = stream_identity(path, include_hash=True)
            self.assertEqual(identity["offset"], 3)
            self.assertEqual(len(str(identity["sha256"])), 64)

    def test_diagnostic_intent_is_one_shot_and_binds_serial_offset(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_bytes(b"before")
            journal = AttemptJournal.create(
                root / "attempt.jsonl",
                diagnostic_token={"status": "not-issued"})
            journal.append("runner-prepared")
            journal.append("qemu-started")
            journal.append("qmp-socket-observed")
            with serial.open("rb") as stream:
                intent = journal.issue_diagnostic_intent(
                    qmp_command_id=f"{journal.attempt_uuid}-qmp-command",
                    serial_path=serial, serial_stream=stream)
            self.assertEqual(intent.serial["offset"], 6)
            self.assertEqual(intent.serial["inode"], serial.stat().st_ino)
            with serial.open("rb") as stream:
                with self.assertRaisesRegex(
                        AttemptJournalError, "no longer accepts"):
                    journal.issue_diagnostic_intent(
                        qmp_command_id=f"{journal.attempt_uuid}-qmp-second",
                        serial_path=serial, serial_stream=stream)

    def test_diagnostic_intent_rejects_terminal_attempt(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial = root / "serial.log"
            serial.write_bytes(b"")
            journal = AttemptJournal.create(
                root / "attempt.jsonl",
                diagnostic_token={"status": "not-issued"})
            journal.append("runner-prepared")
            journal.append("qemu-started")
            journal.append("qmp-socket-observed")
            journal.append("terminal-observed")
            with serial.open("rb") as stream:
                with self.assertRaisesRegex(
                        AttemptJournalError, "no longer accepts"):
                    journal.issue_diagnostic_intent(
                        qmp_command_id=f"{journal.attempt_uuid}-qmp-command",
                        serial_path=serial, serial_stream=stream)


if __name__ == "__main__":
    unittest.main()
