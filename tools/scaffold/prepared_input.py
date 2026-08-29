from __future__ import annotations

import fcntl
import hashlib
import json
import os
import re
import stat
import sys
from collections.abc import Mapping
from typing import Any

from prepare_model import (
    ResourceIdentity,
    encode_resource_identity,
    parse_resource_identity,
)


CHUNK_BYTES = 1024 * 1024
MAX_RECORD_BYTES = 2048
PREPARATION_SCHEMA = "scaffold.sealed-execution-input-preparation.v1"
PREPARATION_IDENTITY_DOMAIN = b"Zero Sealed Execution Input Preparation v1\0"
_SHA256 = re.compile(r"[0-9a-f]{64}")
_RECORD_KEYS = {
    "schema",
    "resource_identity",
    "memfd_device",
    "memfd_inode",
    "memfd_type",
    "memfd_size",
    "content_sha256",
    "seal_mask",
    "identity",
}
_IDENTITY_KEYS = _RECORD_KEYS - {"identity"}


class PreparedInputError(RuntimeError):
    pass


class PreparedInput:
    """Own one inseparable firmware/record fd pair."""

    def __init__(
        self,
        firmware_fd: int,
        record_fd: int,
        record_identity: str,
        resource_identity: ResourceIdentity,
    ) -> None:
        self._firmware_fd = firmware_fd
        self._record_fd = record_fd
        self.record_identity = record_identity
        self.resource_identity = resource_identity

    @property
    def firmware_fd(self) -> int:
        self._require_owned()
        return self._firmware_fd

    @property
    def record_fd(self) -> int:
        self._require_owned()
        return self._record_fd

    def take_fds(self) -> tuple[int, int]:
        """Transfer both descriptors atomically; neither remains owned here."""
        self._require_owned()
        descriptors = (self._firmware_fd, self._record_fd)
        self._firmware_fd = -1
        self._record_fd = -1
        return descriptors

    def close(self) -> None:
        descriptors = (self._firmware_fd, self._record_fd)
        self._firmware_fd = -1
        self._record_fd = -1
        failure: OSError | None = None
        for descriptor in descriptors:
            if descriptor < 0:
                continue
            try:
                os.close(descriptor)
            except OSError as error:
                if failure is None:
                    failure = error
        if failure is not None:
            raise PreparedInputError("failed to close prepared input descriptors") from failure

    def __enter__(self) -> PreparedInput:
        self._require_owned()
        return self

    def __exit__(self, _type: object, _value: object, _traceback: object) -> None:
        self.close()

    def _require_owned(self) -> None:
        if self._firmware_fd < 0 or self._record_fd < 0:
            raise PreparedInputError("prepared input descriptors are no longer owned")


def prepare_file_v1(
    source_fd: int,
    resource_identity: ResourceIdentity,
    *,
    memfd_name: str = "zero-prepared-input",
) -> PreparedInput:
    """Copy an exact ordinary read-only file into a sealed two-fd handoff."""
    _require_linux_sealing()
    resource_identity = _validate_resource_identity(resource_identity)
    if not isinstance(source_fd, int) or isinstance(source_fd, bool) or source_fd < 0:
        raise PreparedInputError("source descriptor is invalid")
    if not isinstance(memfd_name, str) or not memfd_name or "\x00" in memfd_name:
        raise PreparedInputError("memfd name is invalid")

    source_flags = _fcntl(
        source_fd, fcntl.F_GETFL, action="read source descriptor flags",
    )
    if source_flags & os.O_ACCMODE != os.O_RDONLY:
        raise PreparedInputError("file/v1 source descriptor must be read-only")
    if hasattr(os, "O_PATH") and source_flags & os.O_PATH:
        raise PreparedInputError("file/v1 source descriptor must not be O_PATH")

    source_before = _source_observation(source_fd)
    if source_before[3] != resource_identity.size:
        raise PreparedInputError("file/v1 source size does not match ResourceIdentity")

    firmware_fd = -1
    record_write_fd = -1
    record_read_fd = -1
    try:
        firmware_fd = _create_memfd(memfd_name)
        copied_digest = hashlib.sha256()
        copied = 0
        while copied < resource_identity.size:
            try:
                chunk = os.pread(
                    source_fd,
                    min(CHUNK_BYTES, resource_identity.size - copied),
                    copied,
                )
            except OSError as error:
                raise PreparedInputError("failed to read file/v1 source") from error
            if not chunk:
                raise PreparedInputError("file/v1 source ended before ResourceIdentity size")
            copied_digest.update(chunk)
            _write_all(firmware_fd, chunk)
            copied += len(chunk)
        if os.pread(source_fd, 1, resource_identity.size):
            raise PreparedInputError("file/v1 source exceeds ResourceIdentity size")
        if copied_digest.hexdigest() != resource_identity.sha256:
            raise PreparedInputError("file/v1 source hash does not match ResourceIdentity")
        if _source_observation(source_fd) != source_before:
            raise PreparedInputError("file/v1 source identity changed during copy")
        if _readback_hash(firmware_fd, resource_identity.size) != resource_identity.sha256:
            raise PreparedInputError("prepared firmware readback hash does not match ResourceIdentity")

        seals = _seal_mask()
        _fcntl(firmware_fd, fcntl.F_ADD_SEALS, seals, action="seal prepared firmware")
        firmware = _verify_live_firmware_memfd(firmware_fd, resource_identity)

        record_without_identity: dict[str, object] = {
            "schema": PREPARATION_SCHEMA,
            "resource_identity": encode_resource_identity(resource_identity),
            "memfd_device": firmware["device"],
            "memfd_inode": firmware["inode"],
            "memfd_type": "regular-memfd",
            "memfd_size": resource_identity.size,
            "content_sha256": resource_identity.sha256,
            "seal_mask": seals,
        }
        record_identity = _record_identity(record_without_identity)
        record = dict(record_without_identity)
        record["identity"] = record_identity
        record_bytes = _canonical_json(record)
        if len(record_bytes) > MAX_RECORD_BYTES:
            raise PreparedInputError("preparation record exceeds maximum size")

        record_write_fd = _create_memfd(f"{memfd_name}-record")
        _write_all(record_write_fd, record_bytes)
        _fcntl(record_write_fd, fcntl.F_ADD_SEALS, seals, action="seal preparation record")
        if _fcntl(
            record_write_fd, fcntl.F_GET_SEALS, action="read preparation record seals",
        ) != seals:
            raise PreparedInputError("preparation record seal mask is not exact")
        record_read_fd = _reopen_readonly(record_write_fd)
        os.close(record_write_fd)
        record_write_fd = -1

        transferred_firmware_fd = firmware_fd
        transferred_record_fd = record_read_fd
        firmware_fd = -1
        record_read_fd = -1
        return receive_prepared_input(
            transferred_firmware_fd,
            transferred_record_fd,
            record_identity,
            resource_identity,
        )
    except OSError as error:
        raise PreparedInputError("prepared input file operation failed") from error
    finally:
        _close_descriptors(firmware_fd, record_write_fd, record_read_fd)


def receive_prepared_input(
    firmware_fd: int,
    record_fd: int,
    expected_record_identity: str,
    expected_resource_identity: ResourceIdentity,
) -> PreparedInput:
    """Take ownership of both fds, closing both on every validation failure."""
    owned = tuple({
        descriptor
        for descriptor in (firmware_fd, record_fd)
        if isinstance(descriptor, int) and not isinstance(descriptor, bool) and descriptor >= 0
    })
    try:
        _require_linux_sealing()
        _validate_descriptor(firmware_fd, "firmware")
        _validate_descriptor(record_fd, "record")
        if firmware_fd == record_fd:
            raise PreparedInputError("firmware and record descriptors must be distinct")
        if not isinstance(expected_record_identity, str) \
                or _SHA256.fullmatch(expected_record_identity) is None:
            raise PreparedInputError("expected preparation record identity is invalid")
        resource_identity = _validate_resource_identity(expected_resource_identity)

        record = _read_and_verify_record_fd(record_fd)
        observed_record_identity = record["identity"]
        if not isinstance(observed_record_identity, str):
            raise PreparedInputError("preparation record identity is invalid")
        if observed_record_identity != expected_record_identity:
            raise PreparedInputError("preparation record does not match expected identity")
        if record["resource_identity"] != encode_resource_identity(resource_identity):
            raise PreparedInputError("preparation record does not match expected ResourceIdentity")

        firmware = _verify_live_firmware_memfd(firmware_fd, resource_identity)
        expected_firmware = {
            "device": record["memfd_device"],
            "inode": record["memfd_inode"],
            "type": record["memfd_type"],
            "size": record["memfd_size"],
            "sha256": record["content_sha256"],
            "seals": record["seal_mask"],
        }
        if firmware != expected_firmware:
            raise PreparedInputError("preparation record does not match live firmware descriptor")
        try:
            os.lseek(firmware_fd, 0, os.SEEK_SET)
        except OSError as error:
            raise PreparedInputError("prepared firmware is not seekable") from error
        return PreparedInput(
            firmware_fd,
            record_fd,
            observed_record_identity,
            resource_identity,
        )
    except BaseException:
        _close_descriptors(*owned)
        raise


def _verify_live_firmware_memfd(
    descriptor: int,
    resource_identity: ResourceIdentity,
) -> dict[str, object]:
    """Internal primitive; public handoff validation must also bind the record fd."""
    metadata = _fstat(descriptor, "inspect prepared firmware")
    if not stat.S_ISREG(metadata.st_mode) or metadata.st_nlink != 0:
        raise PreparedInputError("prepared firmware is not an anonymous regular file")
    if metadata.st_size != resource_identity.size:
        raise PreparedInputError("prepared firmware size does not match ResourceIdentity")
    _verify_cloexec(descriptor, "prepared firmware")
    status_flags = _fcntl(
        descriptor, fcntl.F_GETFL, action="read prepared firmware status flags",
    )
    if status_flags & os.O_ACCMODE != os.O_RDWR:
        raise PreparedInputError("prepared firmware must retain read-write open-file status")
    seals = _fcntl(descriptor, fcntl.F_GET_SEALS, action="read prepared firmware seals")
    if seals != _seal_mask():
        raise PreparedInputError("prepared firmware seal mask is not exact")
    observed_hash = _readback_hash(descriptor, resource_identity.size)
    if observed_hash != resource_identity.sha256:
        raise PreparedInputError("prepared firmware hash does not match ResourceIdentity")
    return {
        "device": metadata.st_dev,
        "inode": metadata.st_ino,
        "type": "regular-memfd",
        "size": metadata.st_size,
        "sha256": observed_hash,
        "seals": seals,
    }


def _read_and_verify_record_fd(descriptor: int) -> dict[str, object]:
    metadata = _fstat(descriptor, "inspect preparation record")
    if not stat.S_ISREG(metadata.st_mode) or metadata.st_nlink != 0:
        raise PreparedInputError("preparation record is not an anonymous regular file")
    if metadata.st_size <= 0 or metadata.st_size > MAX_RECORD_BYTES:
        raise PreparedInputError("preparation record size is invalid")
    _verify_cloexec(descriptor, "preparation record")
    status_flags = _fcntl(
        descriptor, fcntl.F_GETFL, action="read preparation record status flags",
    )
    if status_flags & os.O_ACCMODE != os.O_RDONLY:
        raise PreparedInputError("preparation record descriptor must be read-only")
    seals = _fcntl(descriptor, fcntl.F_GET_SEALS, action="read preparation record seals")
    if seals != _seal_mask():
        raise PreparedInputError("preparation record seal mask is not exact")
    try:
        encoded = os.pread(descriptor, metadata.st_size, 0)
    except OSError as error:
        raise PreparedInputError("failed to read preparation record") from error
    if len(encoded) != metadata.st_size:
        raise PreparedInputError("preparation record ended before its stated size")
    try:
        record = json.loads(encoded.decode("ascii"), object_pairs_hook=_closed_json_object)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise PreparedInputError("preparation record is not canonical JSON") from error
    if not isinstance(record, dict) or set(record) != _RECORD_KEYS:
        raise PreparedInputError("preparation record has unknown or missing fields")
    if _canonical_json(record) != encoded:
        raise PreparedInputError("preparation record JSON encoding is not canonical")
    _validate_record_fields(record)
    identity_fields = {key: record[key] for key in _IDENTITY_KEYS}
    if _record_identity(identity_fields) != record["identity"]:
        raise PreparedInputError("preparation record contains a forged identity")
    return record


def _validate_record_fields(record: Mapping[str, object]) -> None:
    if record.get("schema") != PREPARATION_SCHEMA:
        raise PreparedInputError("preparation record schema is invalid")
    resource_identity = record.get("resource_identity")
    if not isinstance(resource_identity, str):
        raise PreparedInputError("preparation record ResourceIdentity is invalid")
    try:
        parsed_identity = parse_resource_identity(resource_identity)
    except (ValueError, TypeError) as error:
        raise PreparedInputError("preparation record ResourceIdentity is invalid") from error
    for key in ("memfd_device", "memfd_inode", "memfd_size", "seal_mask"):
        value = record.get(key)
        if not isinstance(value, int) or isinstance(value, bool) or value < 0:
            raise PreparedInputError(f"preparation record {key} is not a canonical uint")
    if record.get("memfd_type") != "regular-memfd":
        raise PreparedInputError("preparation record memfd type is invalid")
    if record.get("memfd_size") != parsed_identity.size:
        raise PreparedInputError("preparation record size does not match ResourceIdentity")
    if record.get("content_sha256") != parsed_identity.sha256:
        raise PreparedInputError("preparation record hash does not match ResourceIdentity")
    if record.get("seal_mask") != _seal_mask():
        raise PreparedInputError("preparation record seal mask is not exact")
    identity = record.get("identity")
    if not isinstance(identity, str) or _SHA256.fullmatch(identity) is None:
        raise PreparedInputError("preparation record identity is invalid")


def _record_identity(record_without_identity: Mapping[str, object]) -> str:
    if set(record_without_identity) != _IDENTITY_KEYS:
        raise PreparedInputError("preparation identity input is not closed")
    return hashlib.sha256(
        PREPARATION_IDENTITY_DOMAIN + _canonical_json(record_without_identity)
    ).hexdigest()


def _canonical_json(value: Mapping[str, object]) -> bytes:
    try:
        return json.dumps(
            value,
            sort_keys=True,
            separators=(",", ":"),
            ensure_ascii=True,
            allow_nan=False,
        ).encode("ascii") + b"\n"
    except (TypeError, ValueError, UnicodeEncodeError) as error:
        raise PreparedInputError("preparation record is not canonical JSON data") from error


def _closed_json_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise PreparedInputError("preparation record contains a duplicate field")
        result[key] = value
    return result


def _validate_resource_identity(value: object) -> ResourceIdentity:
    if not isinstance(value, ResourceIdentity):
        raise PreparedInputError("expected ResourceIdentity is invalid")
    try:
        encode_resource_identity(value)
    except (ValueError, TypeError) as error:
        raise PreparedInputError("expected ResourceIdentity is invalid") from error
    return value


def _source_observation(descriptor: int) -> tuple[int, int, int, int, int, int]:
    metadata = _fstat(descriptor, "inspect file/v1 source")
    if not stat.S_ISREG(metadata.st_mode):
        raise PreparedInputError("file/v1 source is not an ordinary file")
    return (
        metadata.st_dev,
        metadata.st_ino,
        metadata.st_mode,
        metadata.st_size,
        metadata.st_mtime_ns,
        metadata.st_ctime_ns,
    )


def _readback_hash(descriptor: int, expected_size: int) -> str:
    digest = hashlib.sha256()
    observed = 0
    while observed < expected_size:
        try:
            chunk = os.pread(
                descriptor, min(CHUNK_BYTES, expected_size - observed), observed,
            )
        except OSError as error:
            raise PreparedInputError("failed to read prepared memfd") from error
        if not chunk:
            raise PreparedInputError("prepared memfd ended before expected size")
        digest.update(chunk)
        observed += len(chunk)
    if os.pread(descriptor, 1, expected_size):
        raise PreparedInputError("prepared memfd exceeds expected size")
    return digest.hexdigest()


def _write_all(descriptor: int, data: bytes) -> None:
    offset = 0
    while offset < len(data):
        try:
            written = os.write(descriptor, data[offset:])
        except OSError as error:
            raise PreparedInputError("failed to write prepared memfd") from error
        if written <= 0:
            raise PreparedInputError("prepared memfd write made no progress")
        offset += written


def _create_memfd(name: str) -> int:
    try:
        return os.memfd_create(name, os.MFD_ALLOW_SEALING | os.MFD_CLOEXEC)
    except OSError as error:
        raise PreparedInputError("failed to create sealable memfd") from error


def _reopen_readonly(descriptor: int) -> int:
    flags = os.O_RDONLY | os.O_CLOEXEC
    try:
        reopened = os.open(f"/proc/self/fd/{descriptor}", flags)
    except OSError as error:
        raise PreparedInputError("failed to reopen preparation record read-only") from error
    try:
        reopened_stat = os.fstat(reopened)
        original_stat = os.fstat(descriptor)
        if (reopened_stat.st_dev, reopened_stat.st_ino) != \
                (original_stat.st_dev, original_stat.st_ino):
            raise PreparedInputError("read-only preparation record reopen changed identity")
        return reopened
    except BaseException:
        os.close(reopened)
        raise


def _validate_descriptor(descriptor: object, name: str) -> None:
    if not isinstance(descriptor, int) or isinstance(descriptor, bool) or descriptor < 0:
        raise PreparedInputError(f"{name} descriptor is invalid")


def _verify_cloexec(descriptor: int, name: str) -> None:
    descriptor_flags = _fcntl(
        descriptor, fcntl.F_GETFD, action=f"read {name} descriptor flags",
    )
    if descriptor_flags != fcntl.FD_CLOEXEC:
        raise PreparedInputError(f"{name} must have exact FD_CLOEXEC flags")


def _fstat(descriptor: int, action: str) -> os.stat_result:
    try:
        return os.fstat(descriptor)
    except OSError as error:
        raise PreparedInputError(f"failed to {action}") from error


def _fcntl(
    descriptor: int,
    command: int,
    argument: int | None = None,
    *,
    action: str,
) -> int:
    try:
        if argument is None:
            return int(fcntl.fcntl(descriptor, command))
        return int(fcntl.fcntl(descriptor, command, argument))
    except OSError as error:
        raise PreparedInputError(f"failed to {action}") from error


def _close_descriptors(*descriptors: int) -> None:
    for descriptor in set(descriptors):
        if descriptor < 0:
            continue
        try:
            os.close(descriptor)
        except OSError:
            pass


def _seal_mask() -> int:
    return fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL


def _require_linux_sealing() -> None:
    required_os = ("memfd_create", "MFD_ALLOW_SEALING", "MFD_CLOEXEC")
    required_fcntl = (
        "F_ADD_SEALS", "F_GET_SEALS", "F_SEAL_WRITE", "F_SEAL_GROW",
        "F_SEAL_SHRINK", "F_SEAL_SEAL",
    )
    if sys.platform != "linux" or any(not hasattr(os, name) for name in required_os) \
            or any(not hasattr(fcntl, name) for name in required_fcntl):
        raise PreparedInputError("Linux memfd sealing support is required")
