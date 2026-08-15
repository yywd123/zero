from __future__ import annotations

import errno
import fcntl
import json
import os
import socket
import struct
import time
import uuid
from dataclasses import dataclass
from enum import Enum
from pathlib import Path
from typing import Any

from attempt_journal import AttemptJournal, AttemptJournalError, DiagnosticIntent


class QmpError(RuntimeError):
    pass


QMP_JOURNAL_SCHEMA = "scaffold.qmp-journal.v1"


class CommandOutcome(str, Enum):
    ACCEPTED = "accepted"
    REJECTED = "rejected"
    UNKNOWN = "unknown"
    UNAVAILABLE = "unavailable"


class QmpJournalError(QmpError):
    def __init__(self, message: str, *, outcome: CommandOutcome | None = None) -> None:
        super().__init__(message)
        self.outcome = outcome


@dataclass(frozen=True)
class CommandResult:
    command: str
    id: str
    outcome: CommandOutcome
    value: object | None = None
    error: object | None = None

    @property
    def accepted(self) -> bool:
        return self.outcome is CommandOutcome.ACCEPTED


class QmpSession:
    def __init__(
        self,
        socket_path: Path,
        timeout: float = 2.0,
        journal_path: Path | None = None,
        retry_interval: float = 0.05,
        attempt_id: str | None = None,
        attempt_journal_path: Path | None = None,
    ) -> None:
        if timeout <= 0:
            raise ValueError("QMP timeout must be positive")
        if retry_interval <= 0:
            raise ValueError("QMP retry interval must be positive")
        self.socket_path = Path(socket_path)
        self.timeout = timeout
        self.journal_path = Path(journal_path) if journal_path is not None else None
        self.retry_interval = retry_interval
        self.attempt_id = attempt_id or uuid.uuid4().hex
        self.attempt_journal_path = Path(attempt_journal_path) \
            if attempt_journal_path is not None else None
        self.events: list[dict[str, object]] = []
        self.mismatched_responses: list[dict[str, object]] = []
        self.greeting: dict[str, object] | None = None
        self._socket: socket.socket | None = None
        self._buffer = bytearray()
        self._last_outcome: CommandOutcome | None = None

    @property
    def connected(self) -> bool:
        return self._socket is not None

    def __enter__(self) -> QmpSession:
        return self.connect()

    def __exit__(self, _type: object, _value: object, _traceback: object) -> None:
        self.close()

    def connect(self, timeout: float | None = None) -> QmpSession:
        if self.connected:
            return self
        deadline = self._deadline(timeout)
        retryable = {errno.ENOENT, errno.ECONNREFUSED, errno.EAGAIN}
        while True:
            connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                connection.settimeout(max(0.001, deadline - time.monotonic()))
                connection.connect(str(self.socket_path))
                identity = self.socket_path.stat()
                peer_pid, peer_uid, peer_gid = struct.unpack(
                    "3i", connection.getsockopt(
                        socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i")))
                self._journal("connection", socket=str(self.socket_path),
                              socket_device=identity.st_dev,
                              socket_inode=identity.st_ino,
                              peer_pid=peer_pid, peer_uid=peer_uid,
                              peer_gid=peer_gid)
                if self.attempt_journal_path is not None:
                    AttemptJournal(self.attempt_journal_path, self.attempt_id).append(
                        "qmp-socket-observed", socket=str(self.socket_path),
                        socket_device=identity.st_dev, socket_inode=identity.st_ino,
                        peer_pid=peer_pid, peer_uid=peer_uid, peer_gid=peer_gid)
                self._socket = connection
                self._buffer.clear()
                break
            except AttemptJournalError as error:
                connection.close()
                self._socket = None
                raise QmpError(f"QMP attempt journal binding failed: {error}") from error
            except QmpJournalError:
                connection.close()
                self._socket = None
                raise
            except OSError as error:
                connection.close()
                self._socket = None
                remaining = deadline - time.monotonic()
                if remaining <= 0 or error.errno not in retryable:
                    message = f"QMP connect failed: {error}"
                    self._journal("error", error=message)
                    raise QmpError(message) from error
                time.sleep(min(self.retry_interval, remaining))

        try:
            greeting = self._read_message(deadline)
            qmp = greeting.get("QMP")
            if not isinstance(qmp, dict) or not isinstance(qmp.get("version"), dict):
                raise QmpError("invalid QMP greeting")
            self.greeting = greeting
            self._journal("greeting", message=greeting)
            result = self.execute("qmp_capabilities", deadline=deadline)
            if not result.accepted:
                raise QmpError(f"QMP capability negotiation was {result.outcome.value}")
            return self
        except QmpJournalError:
            self._close_without_journal()
            raise
        except (OSError, QmpError) as error:
            try:
                self._journal("error", error=str(error))
            except QmpJournalError:
                self._close_without_journal()
                raise
            self.close(reason="connect failed")
            if isinstance(error, QmpError):
                raise
            raise QmpError(f"QMP connect failed: {error}") from error

    def reconnect(self, timeout: float | None = None) -> QmpSession:
        self.close(reason="reconnect")
        return self.connect(timeout=timeout)

    def close(self, reason: str = "closed") -> None:
        connection = self._socket
        if connection is None:
            return
        self._socket = None
        try:
            connection.close()
        finally:
            self._buffer.clear()
            try:
                self._journal("disconnect", reason=reason)
            except QmpJournalError as error:
                raise QmpJournalError(
                    f"QMP disconnect could not be journaled: {error}",
                    outcome=self._last_outcome) from error

    def execute(
        self,
        command: str,
        arguments: dict[str, object] | None = None,
        *,
        side_effecting: bool = False,
        timeout: float | None = None,
        deadline: float | None = None,
    ) -> CommandResult:
        if command == "inject-nmi":
            raise QmpError("inject-nmi requires durable diagnostic intent")
        if command == "human-monitor-command":
            raise QmpError("human-monitor-command is unavailable in reliable QMP sessions")
        return self._execute(
            command, arguments, side_effecting=side_effecting,
            timeout=timeout, deadline=deadline)

    def _execute(
        self,
        command: str,
        arguments: dict[str, object] | None = None,
        *,
        side_effecting: bool = False,
        timeout: float | None = None,
        deadline: float | None = None,
        command_id: str | None = None,
        diagnostic_intent: DiagnosticIntent | None = None,
        test_disconnect_after_send: bool = False,
    ) -> CommandResult:
        command_id = command_id or self._new_command_id()
        if deadline is None:
            deadline = self._deadline(timeout)
        request: dict[str, object] = {"execute": command, "id": command_id}
        if arguments is not None:
            request["arguments"] = arguments
        command_fields: dict[str, object] = {
            "command": command, "id": command_id, "request": request,
        }
        if diagnostic_intent is not None:
            command_fields.update(
                diagnostic_token=diagnostic_intent.diagnostic_token,
                serial=diagnostic_intent.serial,
            )
        self._journal("command", **command_fields)
        if self._socket is None:
            return self._result(command, command_id, CommandOutcome.UNAVAILABLE,
                                error="QMP session is not connected")

        transmitted = False
        try:
            payload = json.dumps(request, sort_keys=True, separators=(",", ":")).encode("ascii") + b"\r\n"
            self._socket.settimeout(max(0.001, deadline - time.monotonic()))
            # sendall may transmit a prefix before reporting an error.
            transmitted = True
            self._socket.sendall(payload)
            if test_disconnect_after_send:
                self._socket.shutdown(socket.SHUT_RDWR)
            while True:
                message = self._read_message(deadline)
                if "event" in message:
                    self.events.append(message)
                    self._journal("event", message=message)
                    continue
                if message.get("id") != command_id:
                    self.mismatched_responses.append(message)
                    self._journal("response", matched=False, message=message)
                    continue
                if "return" in message and "error" not in message:
                    return self._result(command, command_id, CommandOutcome.ACCEPTED,
                                        value=message["return"], message=message)
                if "error" in message and "return" not in message:
                    return self._result(command, command_id, CommandOutcome.REJECTED,
                                        error=message["error"], message=message)
                raise QmpError("malformed QMP command response")
        except QmpJournalError as error:
            self._close_without_journal()
            if error.outcome is not None:
                raise
            outcome = CommandOutcome.UNKNOWN if transmitted else CommandOutcome.UNAVAILABLE
            raise QmpJournalError(
                f"QMP command {command_id} outcome={outcome.value}; journal failed: "
                f"{error}", outcome=outcome) from error
        except (OSError, QmpError) as error:
            outcome = CommandOutcome.UNKNOWN if transmitted else CommandOutcome.UNAVAILABLE
            # A transmitted side-effecting command is deliberately never retried here.
            if side_effecting and transmitted:
                outcome = CommandOutcome.UNKNOWN
            try:
                self._journal("error", command=command, command_id=command_id,
                              error=str(error), outcome=outcome.value)
            except QmpJournalError as journal_error:
                self._close_without_journal()
                raise QmpJournalError(
                    f"QMP command {command_id} outcome={outcome.value}; failure "
                    f"could not be journaled: {journal_error}", outcome=outcome) \
                    from journal_error
            result = self._result(command, command_id, outcome, error=str(error))
            self.close(reason="command failed")
            return result

    def query_status(self, timeout: float | None = None) -> CommandResult:
        return self.execute("query-status", timeout=timeout)

    def inject_nmi(self, *, serial_path: Path,
                   timeout: float | None = None) -> CommandResult:
        if self._socket is None or self.attempt_journal_path is None:
            raise QmpError("inject-nmi requires a connected attempt-bound session")
        command_id = self._new_command_id()
        try:
            with Path(serial_path).open("rb") as serial_stream:
                intent = AttemptJournal(
                    self.attempt_journal_path, self.attempt_id,
                ).issue_diagnostic_intent(
                    qmp_command_id=command_id, serial_path=Path(serial_path),
                    serial_stream=serial_stream,
                )
                return self._execute(
                    "inject-nmi", side_effecting=True, timeout=timeout,
                    command_id=command_id, diagnostic_intent=intent)
        except (OSError, AttemptJournalError) as error:
            raise QmpError(f"diagnostic intent publication failed: {error}") from error

    def stop(self, timeout: float | None = None) -> CommandResult:
        return self.execute("stop", side_effecting=True, timeout=timeout)

    def quit(self, timeout: float | None = None, *,
             test_disconnect_after_send: bool = False) -> CommandResult:
        return self._execute(
            "quit", side_effecting=True, timeout=timeout,
            test_disconnect_after_send=test_disconnect_after_send,
        )

    def _deadline(self, timeout: float | None) -> float:
        duration = self.timeout if timeout is None else timeout
        if duration <= 0:
            raise ValueError("QMP timeout must be positive")
        return time.monotonic() + duration

    def _new_command_id(self) -> str:
        return f"{self.attempt_id}-qmp-{uuid.uuid4().hex}"

    def _read_message(self, deadline: float) -> dict[str, object]:
        while b"\n" not in self._buffer:
            connection = self._socket
            if connection is None:
                raise QmpError("QMP session is not connected")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise QmpError("QMP response timed out")
            connection.settimeout(remaining)
            try:
                chunk = connection.recv(65536)
            except socket.timeout as error:
                raise QmpError("QMP response timed out") from error
            if not chunk:
                raise QmpError("QMP connection closed")
            self._buffer.extend(chunk)
        line, _, remainder = self._buffer.partition(b"\n")
        self._buffer = bytearray(remainder)
        try:
            message: Any = json.loads(line.rstrip(b"\r"))
        except (UnicodeDecodeError, json.JSONDecodeError) as error:
            raise QmpError("malformed QMP message") from error
        if not isinstance(message, dict):
            raise QmpError("QMP message is not an object")
        return message

    def _result(
        self,
        command: str,
        command_id: str,
        outcome: CommandOutcome,
        *,
        value: object | None = None,
        error: object | None = None,
        message: dict[str, object] | None = None,
    ) -> CommandResult:
        fields: dict[str, object] = {
            "command": command,
            "id": command_id,
            "outcome": outcome.value,
        }
        if message is not None:
            fields["message"] = message
        if error is not None:
            fields["error"] = error
        try:
            self._journal("response", **fields)
        except QmpJournalError as error:
            self._close_without_journal()
            raise QmpJournalError(
                f"QMP command {command_id} outcome={outcome.value}; response "
                f"could not be journaled: {error}", outcome=outcome) from error
        self._last_outcome = outcome
        return CommandResult(command, command_id, outcome, value, error)

    def _close_without_journal(self) -> None:
        connection = self._socket
        self._socket = None
        self._buffer.clear()
        if connection is not None:
            connection.close()

    def _journal(self, record: str, **fields: object) -> None:
        if self.journal_path is None:
            return
        try:
            with self.journal_path.open("a+b") as journal:
                fcntl.flock(journal.fileno(), fcntl.LOCK_EX)
                journal.seek(0)
                records = []
                for expected, line in enumerate(journal.read().splitlines(), 1):
                    entry = json.loads(line)
                    if not isinstance(entry, dict) \
                            or entry.get("schema") != QMP_JOURNAL_SCHEMA \
                            or entry.get("attempt_id") != self.attempt_id \
                            or entry.get("sequence") != expected:
                        raise QmpJournalError(
                            "existing QMP journal contract mismatch")
                    records.append(entry)
                entry = {
                    "schema": QMP_JOURNAL_SCHEMA,
                    "attempt_id": self.attempt_id,
                    "sequence": len(records) + 1,
                    "record": record,
                    **fields,
                }
                journal.seek(0, os.SEEK_END)
                journal.write((json.dumps(
                    entry, sort_keys=True, separators=(",", ":"),
                    ensure_ascii=True) + "\n").encode("ascii"))
                journal.flush()
                os.fsync(journal.fileno())
                fcntl.flock(journal.fileno(), fcntl.LOCK_UN)
            descriptor = os.open(self.journal_path.parent,
                                 os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(descriptor)
            finally:
                os.close(descriptor)
        except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
            raise QmpJournalError(f"QMP journal write failed: {error}") from error


def quit_qemu(
    socket_path: Path,
    timeout: float = 2.0,
    journal_path: Path | None = None,
    attempt_id: str | None = None,
    attempt_journal_path: Path | None = None,
    test_disconnect_after_send: bool = False,
) -> None:
    with QmpSession(socket_path, timeout=timeout, journal_path=journal_path,
                    attempt_id=attempt_id,
                    attempt_journal_path=attempt_journal_path) as session:
        result = session.quit(
            test_disconnect_after_send=test_disconnect_after_send)
        if not result.accepted:
            raise QmpError(f"QMP quit was {result.outcome.value}: {result.error}")
