from __future__ import annotations

import json
import socket
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from typing import Callable
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from qmp import CommandOutcome, QmpError, QmpJournalError, QmpSession, quit_qemu
from attempt_journal import AttemptJournal


GREETING = {"QMP": {"capabilities": [], "version": {}}}


class QmpServer:
    def __init__(
        self,
        socket_path: Path,
        handler: Callable[[socket.socket, object, list[dict[str, object]]], None],
        delay: float = 0,
    ) -> None:
        self.socket_path = socket_path
        self.handler = handler
        self.delay = delay
        self.commands: list[dict[str, object]] = []
        self.ready = threading.Event()
        self.error: BaseException | None = None
        self.thread = threading.Thread(target=self._run)

    def __enter__(self) -> QmpServer:
        self.thread.start()
        if not self.delay:
            self.assert_ready()
        return self

    def __exit__(self, _type: object, _value: object, _traceback: object) -> None:
        self.thread.join(timeout=2)
        if self.thread.is_alive():
            raise AssertionError("QMP test server did not exit")
        if self.error is not None:
            raise self.error

    def assert_ready(self) -> None:
        if not self.ready.wait(1):
            raise AssertionError("QMP test server was not ready")

    def _run(self) -> None:
        try:
            if self.delay:
                time.sleep(self.delay)
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
                listener.bind(str(self.socket_path))
                listener.listen(1)
                self.ready.set()
                connection, _ = listener.accept()
                with connection, connection.makefile("rwb", buffering=0) as stream:
                    self.handler(connection, stream, self.commands)
        except BaseException as error:
            self.error = error
            self.ready.set()


def send(stream: object, message: dict[str, object]) -> None:
    stream.write(json.dumps(message, separators=(",", ":")).encode("ascii") + b"\r\n")


def receive(stream: object, commands: list[dict[str, object]]) -> dict[str, object]:
    command = json.loads(stream.readline())
    commands.append(command)
    return command


def negotiate(stream: object, commands: list[dict[str, object]]) -> None:
    send(stream, GREETING)
    command = receive(stream, commands)
    if command["execute"] != "qmp_capabilities":
        raise AssertionError(command)
    send(stream, {"return": {}, "id": command["id"]})


def prepare_attempt(root: Path) -> tuple[AttemptJournal, Path]:
    serial = root / "serial.log"
    serial.write_bytes(b"before-intent\n")
    attempt = AttemptJournal.create(
        root / "attempt.jsonl",
        diagnostic_token={"status": "not-issued"},
    )
    attempt.append("runner-prepared")
    attempt.append("qemu-started")
    return attempt, serial


class QmpTests(unittest.TestCase):
    def test_delayed_socket_connect_and_unique_ids(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                for _ in range(2):
                    command = receive(stream, commands)
                    send(stream, {"return": {"status": "running"}, "id": command["id"]})

            with QmpServer(socket_path, handler, delay=0.1) as server:
                with QmpSession(socket_path, timeout=1, retry_interval=0.01,
                                attempt_id="test") as session:
                    first = session.query_status()
                    second = session.query_status()
            self.assertTrue(first.accepted)
            self.assertNotEqual(first.id, second.id)
            ids = [str(item["id"]) for item in server.commands]
            self.assertEqual(len(ids), len(set(ids)))
            self.assertTrue(all(item.startswith("test-qmp-") for item in ids))

    def test_missing_socket_obeys_deadline(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            started = time.monotonic()
            with self.assertRaisesRegex(QmpError, "connect failed"):
                QmpSession(Path(directory) / "missing.sock", timeout=0.12,
                           retry_interval=0.01).connect()
            elapsed = time.monotonic() - started
            self.assertGreaterEqual(elapsed, 0.1)
            self.assertLess(elapsed, 0.5)

    def test_strict_greeting(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            socket_path = root / "qmp.sock"
            attempt, serial = prepare_attempt(root)

            def handler(_connection: socket.socket, stream: object,
                        _commands: list[dict[str, object]]) -> None:
                send(stream, {"event": "READY"})

            with QmpServer(socket_path, handler):
                with self.assertRaisesRegex(QmpError, "invalid QMP greeting"):
                    QmpSession(socket_path).connect()

    def test_events_and_mismatched_responses_are_retained(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                command = receive(stream, commands)
                send(stream, {"event": "STOP", "data": {"reason": "test"}})
                send(stream, {"return": {"wrong": True}, "id": "qmp-other"})
                send(stream, {"return": {"status": "paused"}, "id": command["id"]})

            with QmpServer(socket_path, handler):
                with QmpSession(socket_path) as session:
                    result = session.query_status()
                    self.assertEqual(result.value, {"status": "paused"})
                    self.assertEqual(session.events[0]["event"], "STOP")
                    self.assertEqual(session.mismatched_responses[0]["id"], "qmp-other")

    def test_rejection_is_explicit_and_quit_wrapper_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                command = receive(stream, commands)
                send(stream, {"error": {"class": "CommandNotFound", "desc": "no"},
                              "id": command["id"]})

            with QmpServer(socket_path, handler):
                with QmpSession(socket_path) as session:
                    result = session.stop()
            self.assertEqual(result.outcome, CommandOutcome.REJECTED)
            self.assertEqual(result.error["class"], "CommandNotFound")

            socket_path.unlink()
            with QmpServer(socket_path, handler):
                with self.assertRaisesRegex(QmpError, "quit was rejected"):
                    quit_qemu(socket_path)

    def test_disconnect_after_side_effecting_send_is_unknown_and_not_replayed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            socket_path = root / "qmp.sock"
            qmp_journal = root / "qmp.jsonl"
            attempt, serial = prepare_attempt(root)

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                receive(stream, commands)

            with QmpServer(socket_path, handler) as server:
                with QmpSession(
                        socket_path, attempt_id=attempt.attempt_uuid,
                        journal_path=qmp_journal,
                        attempt_journal_path=attempt.path) as session:
                    result = session.inject_nmi(serial_path=serial)
                    self.assertFalse(session.connected)
            self.assertEqual(result.outcome, CommandOutcome.UNKNOWN)
            self.assertEqual([item["execute"] for item in server.commands],
                             ["qmp_capabilities", "inject-nmi"])
            attempt_records = [json.loads(line) for line in
                               attempt.path.read_text(encoding="ascii").splitlines()]
            intent = next(record for record in attempt_records
                          if record["record"] == "diagnostic-intent")
            qmp_records = [json.loads(line) for line in
                           qmp_journal.read_text(encoding="ascii").splitlines()]
            command = next(record for record in qmp_records
                           if record.get("command") == "inject-nmi"
                           and record["record"] == "command")
            self.assertEqual(command["id"], intent["qmp_command_id"])
            self.assertEqual(command["diagnostic_token"], intent["diagnostic_token"])

    def test_quit_disconnect_after_send_is_unknown_and_not_replayed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            socket_path = root / "qmp.sock"
            qmp_journal = root / "qmp.jsonl"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                receive(stream, commands)

            with QmpServer(socket_path, handler) as server:
                with self.assertRaisesRegex(QmpError, "quit was unknown"):
                    quit_qemu(
                        socket_path, journal_path=qmp_journal,
                        attempt_id="test",
                        test_disconnect_after_send=True,
                    )
            self.assertEqual([item["execute"] for item in server.commands],
                             ["qmp_capabilities", "quit"])
            records = [json.loads(line) for line in
                       qmp_journal.read_text(encoding="ascii").splitlines()]
            outcomes = [record.get("outcome") for record in records
                        if record.get("command") == "quit"]
            self.assertIn("unknown", outcomes)

    def test_inject_nmi_fails_closed_without_attempt_binding(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)

            with QmpServer(socket_path, handler):
                with QmpSession(socket_path) as session:
                    with self.assertRaisesRegex(QmpError, "attempt-bound"):
                        session.inject_nmi(serial_path=Path(directory) / "serial.log")

    def test_generic_execute_cannot_bypass_diagnostic_intent(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)

            with QmpServer(socket_path, handler):
                with QmpSession(socket_path) as session:
                    with self.assertRaisesRegex(QmpError, "durable diagnostic intent"):
                        session.execute("inject-nmi", side_effecting=True)
                    with self.assertRaisesRegex(QmpError, "human-monitor-command"):
                        session.execute("human-monitor-command", {
                            "command-line": "nmi",
                        }, side_effecting=True)

    def test_unavailable_and_bounded_explicit_reconnect(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"
            session = QmpSession(socket_path, timeout=0.1, retry_interval=0.01)
            result = session.stop()
            self.assertEqual(result.outcome, CommandOutcome.UNAVAILABLE)

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                command = receive(stream, commands)
                send(stream, {"return": {}, "id": command["id"]})

            with QmpServer(socket_path, handler):
                session.reconnect(timeout=0.5)
                self.assertTrue(session.quit().accepted)
                session.close()

    def test_all_operations(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            socket_path = root / "qmp.sock"
            attempt, serial = prepare_attempt(root)

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                for _ in range(4):
                    command = receive(stream, commands)
                    value = {"status": "running"} if command["execute"] == "query-status" else {}
                    send(stream, {"return": value, "id": command["id"]})

            with QmpServer(socket_path, handler) as server:
                with QmpSession(
                        socket_path, attempt_id=attempt.attempt_uuid,
                        attempt_journal_path=attempt.path) as session:
                    results = [session.query_status(),
                               session.inject_nmi(serial_path=serial),
                               session.stop(), session.quit()]
            self.assertTrue(all(result.accepted for result in results))
            self.assertEqual([item["execute"] for item in server.commands], [
                "qmp_capabilities", "query-status", "inject-nmi", "stop", "quit",
            ])

    def test_journal_is_canonical_jsonl_and_complete(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"
            journal_path = Path(directory) / "qmp.jsonl"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                command = receive(stream, commands)
                send(stream, {"event": "RESET"})
                send(stream, {"return": {}, "id": "stale"})
                stream.write(b"[]\r\n")

            with QmpServer(socket_path, handler):
                with QmpSession(socket_path, journal_path=journal_path) as session:
                    result = session.stop()
                    self.assertEqual(result.outcome, CommandOutcome.UNKNOWN)

            lines = journal_path.read_text(encoding="ascii").splitlines()
            records = [json.loads(line) for line in lines]
            self.assertTrue(all(
                line == json.dumps(record, sort_keys=True, separators=(",", ":"))
                for line, record in zip(lines, records)
            ))
            self.assertTrue(all(record["schema"] == "scaffold.qmp-journal.v1"
                                for record in records))
            self.assertEqual([record["sequence"] for record in records],
                             list(range(1, len(records) + 1)))
            kinds = [record["record"] for record in records]
            for kind in ("connection", "greeting", "command", "response",
                         "event", "error", "disconnect"):
                self.assertIn(kind, kinds)
            self.assertTrue(any(record.get("matched") is False for record in records))

    def test_journal_failure_preserves_observed_command_outcome(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"
            journal_path = Path(directory) / "qmp.jsonl"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                command = receive(stream, commands)
                send(stream, {"return": {}, "id": command["id"]})

            with QmpServer(socket_path, handler):
                with QmpSession(socket_path, journal_path=journal_path) as session:
                    original = session._journal

                    def failing_journal(record: str, **fields: object) -> None:
                        if record == "response" and fields.get("command") == "stop":
                            raise QmpJournalError("forced journal failure")
                        original(record, **fields)

                    with mock.patch.object(session, "_journal",
                                           side_effect=failing_journal):
                        with self.assertRaises(QmpJournalError) as raised:
                            session.stop()
                    self.assertEqual(raised.exception.outcome, CommandOutcome.ACCEPTED)
                    self.assertFalse(session.connected)

    def test_connection_journal_failure_does_not_mark_session_connected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"

            def handler(_connection: socket.socket, stream: object,
                        _commands: list[dict[str, object]]) -> None:
                return

            with QmpServer(socket_path, handler):
                session = QmpSession(socket_path, journal_path=Path(directory))
                with self.assertRaisesRegex(QmpJournalError, "journal write failed"):
                    session.connect()
                self.assertFalse(session.connected)

    def test_socket_identity_is_mirrored_to_attempt_journal(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            socket_path = root / "qmp.sock"
            attempt = AttemptJournal.create(root / "attempt.jsonl")

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                command = receive(stream, commands)
                send(stream, {"return": {}, "id": command["id"]})

            with QmpServer(socket_path, handler):
                with QmpSession(
                        socket_path, attempt_id=attempt.attempt_uuid,
                        attempt_journal_path=attempt.path) as session:
                    self.assertTrue(session.quit().accepted)
            records = [json.loads(line) for line in attempt.path.read_text(
                encoding="ascii").splitlines()]
            observed = [record for record in records
                        if record["record"] == "qmp-socket-observed"]
            self.assertEqual(len(observed), 1)
            self.assertEqual(observed[0]["socket"], str(socket_path))

    def test_disconnect_journal_failure_preserves_last_outcome(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            socket_path = Path(directory) / "qmp.sock"

            def handler(_connection: socket.socket, stream: object,
                        commands: list[dict[str, object]]) -> None:
                negotiate(stream, commands)
                command = receive(stream, commands)
                send(stream, {"return": {}, "id": command["id"]})

            with QmpServer(socket_path, handler):
                session = QmpSession(socket_path).connect()
                self.assertTrue(session.stop().accepted)
                with mock.patch.object(
                        session, "_journal",
                        side_effect=QmpJournalError("forced disconnect failure")):
                    with self.assertRaises(QmpJournalError) as raised:
                        session.close()
                self.assertEqual(raised.exception.outcome, CommandOutcome.ACCEPTED)


if __name__ == "__main__":
    unittest.main()
