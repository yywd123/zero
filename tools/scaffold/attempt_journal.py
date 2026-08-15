from __future__ import annotations

import fcntl
import json
import os
import stat
import uuid
from dataclasses import dataclass
from pathlib import Path
from typing import BinaryIO

import common


ATTEMPT_JOURNAL_SCHEMA = "scaffold.attempt-journal.v1"


class AttemptJournalError(RuntimeError):
    pass


@dataclass(frozen=True)
class DiagnosticIntent:
    attempt_uuid: str
    diagnostic_token: str
    qmp_command_id: str
    serial: dict[str, object]


class AttemptJournal:
    def __init__(self, path: Path, attempt_uuid: str) -> None:
        try:
            parsed = uuid.UUID(attempt_uuid)
        except ValueError as error:
            raise AttemptJournalError("attempt UUID is invalid") from error
        if str(parsed) != attempt_uuid:
            raise AttemptJournalError("attempt UUID is not canonical")
        self.path = Path(path)
        self.attempt_uuid = attempt_uuid

    @classmethod
    def create(cls, path: Path, **fields: object) -> AttemptJournal:
        journal = cls(path, str(uuid.uuid4()))
        journal.append("attempt-created", **fields)
        return journal

    def append(self, record: str, *, unique: bool = False, **fields: object) -> bool:
        if not record:
            raise AttemptJournalError("attempt journal record type is empty")
        self.path.parent.mkdir(parents=True, exist_ok=True)
        try:
            with self.path.open("a+b") as stream:
                fcntl.flock(stream.fileno(), fcntl.LOCK_EX)
                stream.seek(0)
                existing = stream.read().splitlines()
                records = self._validate_existing(existing)
                if unique and any(entry.get("record") == record for entry in records):
                    return False
                sequence = len(records) + 1
                entry = {
                    "schema": ATTEMPT_JOURNAL_SCHEMA,
                    "attempt_uuid": self.attempt_uuid,
                    "sequence": sequence,
                    "record": record,
                    **fields,
                }
                encoded = common.canonical_json(entry)
                stream.seek(0, os.SEEK_END)
                stream.write(encoded)
                stream.flush()
                os.fsync(stream.fileno())
                fcntl.flock(stream.fileno(), fcntl.LOCK_UN)
            common.fsync_directory(self.path.parent)
            return True
        except OSError as error:
            raise AttemptJournalError(f"attempt journal write failed: {error}") from error

    def _validate_existing(self, lines: list[bytes]) -> list[dict[str, object]]:
        records: list[dict[str, object]] = []
        for expected, line in enumerate(lines, start=1):
            try:
                entry = json.loads(line)
            except (UnicodeDecodeError, json.JSONDecodeError) as error:
                raise AttemptJournalError("existing attempt journal is malformed") from error
            if not isinstance(entry, dict) \
                    or entry.get("schema") != ATTEMPT_JOURNAL_SCHEMA \
                    or entry.get("attempt_uuid") != self.attempt_uuid \
                    or entry.get("sequence") != expected:
                raise AttemptJournalError("existing attempt journal contract mismatch")
            records.append(entry)
        return records

    def issue_diagnostic_intent(
        self,
        *,
        qmp_command_id: str,
        serial_path: Path,
        serial_stream: BinaryIO,
    ) -> DiagnosticIntent:
        if not qmp_command_id.startswith(f"{self.attempt_uuid}-qmp-"):
            raise AttemptJournalError("diagnostic QMP command ID is invalid")
        try:
            serial_stat = os.fstat(serial_stream.fileno())
        except OSError as error:
            raise AttemptJournalError(
                f"diagnostic serial observation failed: {error}") from error
        if not stat.S_ISREG(serial_stat.st_mode):
            raise AttemptJournalError("diagnostic serial stream is not a regular file")
        serial = {
            "status": "observed",
            "path": str(serial_path),
            "device": serial_stat.st_dev,
            "inode": serial_stat.st_ino,
            "offset": serial_stat.st_size,
        }
        token = str(uuid.uuid4())
        try:
            with self.path.open("a+b") as journal:
                fcntl.flock(journal.fileno(), fcntl.LOCK_EX)
                journal.seek(0)
                records = self._validate_existing(journal.read().splitlines())
                created = records[0] if records else None
                diagnostic = created.get("diagnostic_token") \
                    if isinstance(created, dict) else None
                kinds = [str(record.get("record")) for record in records]
                if not isinstance(diagnostic, dict) \
                        or diagnostic.get("status") != "not-issued" \
                        or kinds.count("attempt-created") != 1 \
                        or kinds.count("runner-prepared") != 1 \
                        or kinds.count("qemu-started") != 1 \
                        or "qmp-socket-observed" not in kinds \
                        or not (kinds.index("attempt-created")
                                < kinds.index("runner-prepared")
                                < kinds.index("qemu-started")
                                < kinds.index("qmp-socket-observed")):
                    raise AttemptJournalError(
                        "attempt is not ready for diagnostic intent")
                if any(record.get("record") in {"diagnostic-intent",
                                                 "terminal-observed"}
                       for record in records):
                    raise AttemptJournalError(
                        "attempt no longer accepts diagnostic intent")
                entry = {
                    "schema": ATTEMPT_JOURNAL_SCHEMA,
                    "attempt_uuid": self.attempt_uuid,
                    "sequence": len(records) + 1,
                    "record": "diagnostic-intent",
                    "action": "qmp-inject-nmi",
                    "diagnostic_token": token,
                    "qmp_command_id": qmp_command_id,
                    "serial": serial,
                }
                journal.seek(0, os.SEEK_END)
                journal.write(common.canonical_json(entry))
                journal.flush()
                os.fsync(journal.fileno())
                fcntl.flock(journal.fileno(), fcntl.LOCK_UN)
            common.fsync_directory(self.path.parent)
        except OSError as error:
            raise AttemptJournalError(
                f"diagnostic intent publication failed: {error}") from error
        return DiagnosticIntent(
            self.attempt_uuid, token, qmp_command_id, serial)


def process_start_identity(pid: int, command: list[str]) -> dict[str, object]:
    identity: dict[str, object] = {
        "status": "partial",
        "pid": pid,
        "argv_sha256": common.value_identity(command),
    }
    try:
        boot_id = Path("/proc/sys/kernel/random/boot_id").read_text(
            encoding="ascii", errors="strict").strip()
        stat_text = Path(f"/proc/{pid}/stat").read_text(
            encoding="ascii", errors="strict")
        close = stat_text.rfind(")")
        fields = stat_text[close + 2:].split()
        executable = Path(f"/proc/{pid}/exe").resolve(strict=True)
        executable_stat = executable.stat()
        if close < 0 or len(fields) <= 19:
            raise ValueError("process stat is incomplete")
        identity.update(
            status="observed",
            host_boot_id=boot_id,
            proc_start_ticks=int(fields[19]),
            executable_path=str(executable),
            executable_device=executable_stat.st_dev,
            executable_inode=executable_stat.st_ino,
        )
    except (OSError, UnicodeDecodeError, ValueError) as error:
        identity["reason"] = str(error)
    return identity


def stream_identity(path: Path, *, include_hash: bool = False) -> dict[str, object]:
    try:
        identity = path.stat()
    except OSError as error:
        return {"status": "unobserved", "path": str(path), "reason": str(error)}
    result: dict[str, object] = {
        "status": "observed",
        "path": str(path),
        "device": identity.st_dev,
        "inode": identity.st_ino,
        "offset": identity.st_size,
    }
    if include_hash and path.is_file():
        result["sha256"] = common.sha256_file(path)
    return result
