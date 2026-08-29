from __future__ import annotations

import ctypes
import errno
import fcntl
import hashlib
import os
import platform
import stat
import sys

import prepare_model
import prepare_store


CHUNK_BYTES = 1024 * 1024
_SOURCE_REASONS = {
    "LOCAL_NOT_FOUND", "LOCAL_DENIED", "LOCAL_UNSAFE", "TRUNCATED", "OVERSIZED",
    "READ_FAILED", "HASH_MISMATCH",
}

_SYS_OPENAT2_X86_64 = 437
_RESOLVE_NO_XDEV = 0x01
_RESOLVE_NO_MAGICLINKS = 0x02
_RESOLVE_NO_SYMLINKS = 0x04
_RESOLVE_BENEATH = 0x08
_RESOLVE_IN_ROOT = 0x10


class PrepareSourceError(RuntimeError):
    def __init__(
        self, reason: str, message: str, *, observed_size: int | None = None,
    ) -> None:
        if reason not in _SOURCE_REASONS:
            raise ValueError("Prepare source reason is invalid")
        if observed_size is not None and (
            not isinstance(observed_size, int) or isinstance(observed_size, bool)
            or observed_size < 0
        ):
            raise ValueError("Prepare source observed size is invalid")
        super().__init__(message)
        self.reason = reason
        self.observed_size = observed_size


class _OpenHow(ctypes.Structure):
    _fields_ = [
        ("flags", ctypes.c_uint64),
        ("mode", ctypes.c_uint64),
        ("resolve", ctypes.c_uint64),
    ]


def copy_source_candidate(
    source: prepare_model.SourceDescriptor,
    identity: prepare_model.ResourceIdentity,
    staging_fd: int,
    *,
    project_root_fd: int,
) -> None:
    """Securely open one local source candidate and copy its exact bytes."""
    _require_supported_host()
    _validate_source(source)
    _validate_identity(identity)
    _validate_project_root(project_root_fd)
    _validate_staging(staging_fd)

    source_fd = _open_source(source, project_root_fd)
    try:
        source_flags = _fd_flags(source_fd, "source")
        if source_flags & os.O_ACCMODE != os.O_RDONLY:
            raise PrepareSourceError(
                "LOCAL_UNSAFE", "source candidate descriptor is not read-only",
            )
        if hasattr(os, "O_PATH") and source_flags & os.O_PATH:
            raise PrepareSourceError(
                "LOCAL_UNSAFE", "source candidate descriptor must not be O_PATH",
            )
        before = _source_observation(source_fd)
        try:
            os.lseek(source_fd, 0, os.SEEK_SET)
        except OSError as error:
            raise PrepareSourceError(
                "LOCAL_UNSAFE", "source candidate is not seekable",
            ) from error

        digest = hashlib.sha256()
        copied = 0
        while copied < identity.size:
            try:
                chunk = os.read(source_fd, min(CHUNK_BYTES, identity.size - copied))
            except OSError as error:
                raise PrepareSourceError(
                    "READ_FAILED", "failed to read source candidate",
                    observed_size=copied,
                ) from error
            if not chunk:
                raise PrepareSourceError(
                    "TRUNCATED", "source candidate ended before expected size",
                    observed_size=copied,
                )
            digest.update(chunk)
            _write_all(staging_fd, chunk)
            copied += len(chunk)
        try:
            exceeds_size = bool(os.read(source_fd, 1))
        except OSError as error:
            raise PrepareSourceError(
                "READ_FAILED", "failed to verify source candidate size limit",
                observed_size=copied,
            ) from error
        if exceeds_size:
            raise PrepareSourceError(
                "OVERSIZED", "source candidate exceeds ResourceIdentity size",
                observed_size=copied + 1,
            )
        if digest.hexdigest() != identity.sha256:
            raise PrepareSourceError(
                "HASH_MISMATCH", "source candidate hash does not match ResourceIdentity",
                observed_size=copied,
            )
        if _source_observation(source_fd) != before:
            raise PrepareSourceError(
                "LOCAL_UNSAFE", "source candidate changed during copy",
                observed_size=copied,
            )
        try:
            staging_after = os.fstat(staging_fd)
        except OSError as error:
            raise PrepareSourceError(
                "READ_FAILED", "failed to inspect copied staging descriptor",
                observed_size=copied,
            ) from error
        if not stat.S_ISREG(staging_after.st_mode) or staging_after.st_size != identity.size:
            raise PrepareSourceError(
                "READ_FAILED", "staging size does not match ResourceIdentity",
                observed_size=staging_after.st_size,
            )
    finally:
        os.close(source_fd)


def _validate_source(source: prepare_model.SourceDescriptor) -> None:
    if not isinstance(source, prepare_model.SourceDescriptor):
        raise PrepareSourceError("LOCAL_UNSAFE", "source candidate is not a SourceDescriptor")
    try:
        kind, locator = prepare_model.parse_source_locator(
            source.locator, allow_https=False,
        )
    except prepare_model.PrepareModelError as error:
        raise PrepareSourceError("LOCAL_UNSAFE", "source candidate locator is invalid") from error
    if source.kind != kind or source.locator != locator or kind not in {"project", "file"}:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "source candidate kind does not match its locator",
        )


def _validate_identity(identity: prepare_model.ResourceIdentity) -> None:
    if not isinstance(identity, prepare_model.ResourceIdentity):
        raise PrepareSourceError("LOCAL_UNSAFE", "source identity is not a ResourceIdentity")
    try:
        prepare_model.encode_resource_identity(identity)
    except prepare_model.PrepareModelError as error:
        raise PrepareSourceError("LOCAL_UNSAFE", "ResourceIdentity is invalid") from error


def _validate_project_root(descriptor: int) -> None:
    if not isinstance(descriptor, int) or isinstance(descriptor, bool) or descriptor < 0:
        raise PrepareSourceError("LOCAL_UNSAFE", "project root descriptor is invalid")
    try:
        metadata = os.fstat(descriptor)
    except OSError as error:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "failed to inspect project root descriptor",
        ) from error
    if not stat.S_ISDIR(metadata.st_mode):
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "project root descriptor is not a directory",
        )


def _validate_staging(descriptor: int) -> None:
    if not isinstance(descriptor, int) or isinstance(descriptor, bool) or descriptor < 0:
        raise PrepareSourceError("LOCAL_UNSAFE", "staging descriptor is invalid")
    try:
        metadata = os.fstat(descriptor)
    except OSError as error:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "failed to inspect staging descriptor",
        ) from error
    if not stat.S_ISREG(metadata.st_mode):
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "staging descriptor is not an ordinary file",
        )
    flags = _fd_flags(descriptor, "staging")
    if flags & os.O_ACCMODE == os.O_RDONLY:
        raise PrepareSourceError("LOCAL_UNSAFE", "staging descriptor is not writable")
    if flags & os.O_APPEND:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "staging descriptor must not use O_APPEND",
        )
    if metadata.st_size != 0:
        raise PrepareSourceError("LOCAL_UNSAFE", "staging descriptor is not empty")
    try:
        os.lseek(descriptor, 0, os.SEEK_SET)
    except OSError as error:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "staging descriptor is not seekable",
        ) from error


def _open_source(
    source: prepare_model.SourceDescriptor,
    project_root_fd: int,
) -> int:
    flags = os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK
    if source.kind == "project":
        path = source.locator.removeprefix("project:")
        return _openat2(
            project_root_fd,
            path,
            flags,
            _RESOLVE_BENEATH | _RESOLVE_NO_MAGICLINKS
            | _RESOLVE_NO_SYMLINKS | _RESOLVE_NO_XDEV,
        )

    root_flags = os.O_CLOEXEC | os.O_DIRECTORY
    root_flags |= getattr(os, "O_PATH", os.O_RDONLY)
    try:
        root_fd = os.open("/", root_flags)
    except OSError as error:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "failed to open absolute filesystem root",
        ) from error
    try:
        path = source.locator.removeprefix("file://")
        return _openat2(
            root_fd,
            path,
            flags,
            _RESOLVE_IN_ROOT | _RESOLVE_NO_MAGICLINKS | _RESOLVE_NO_SYMLINKS,
        )
    finally:
        os.close(root_fd)


def _openat2(directory_fd: int, path: str, flags: int, resolve: int) -> int:
    how = _OpenHow(flags=flags, mode=0, resolve=resolve)
    libc = ctypes.CDLL(None, use_errno=True)
    result = libc.syscall(
        ctypes.c_long(_SYS_OPENAT2_X86_64),
        ctypes.c_int(directory_fd),
        ctypes.c_char_p(os.fsencode(path)),
        ctypes.byref(how),
        ctypes.c_size_t(ctypes.sizeof(how)),
    )
    if result < 0:
        error_number = ctypes.get_errno()
        if error_number == errno.ENOSYS:
            raise PrepareSourceError(
                "LOCAL_UNSAFE", "openat2 is unavailable; no fallback is permitted",
            )
        if error_number == errno.ENOENT:
            reason = "LOCAL_NOT_FOUND"
        elif error_number in {errno.EACCES, errno.EPERM}:
            reason = "LOCAL_DENIED"
        elif error_number in {errno.ELOOP, errno.EXDEV, errno.ENOTDIR, errno.ENXIO}:
            reason = "LOCAL_UNSAFE"
        else:
            reason = "READ_FAILED"
        raise PrepareSourceError(
            reason,
            f"failed to open source candidate with openat2: {os.strerror(error_number)}",
        ) from OSError(error_number, os.strerror(error_number))
    return int(result)


def _source_observation(descriptor: int) -> tuple[int, ...]:
    try:
        metadata = os.fstat(descriptor)
    except OSError as error:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "failed to inspect source candidate",
        ) from error
    if not stat.S_ISREG(metadata.st_mode):
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "source candidate is not an ordinary file",
        )
    return (
        metadata.st_dev,
        metadata.st_ino,
        metadata.st_size,
        metadata.st_mode,
        metadata.st_nlink,
        metadata.st_uid,
        metadata.st_gid,
        metadata.st_mtime_ns,
        metadata.st_ctime_ns,
    )


def _fd_flags(descriptor: int, name: str) -> int:
    try:
        return int(fcntl.fcntl(descriptor, fcntl.F_GETFL))
    except OSError as error:
        raise PrepareSourceError(
            "LOCAL_UNSAFE", f"failed to read {name} descriptor flags",
        ) from error


def _write_all(descriptor: int, content: bytes) -> None:
    view = memoryview(content)
    while view:
        try:
            written = os.write(descriptor, view)
        except OSError as error:
            raise prepare_store.PreparePublicationError(
                "failed to write staging descriptor",
            ) from error
        if written <= 0:
            raise prepare_store.PreparePublicationError(
                "staging descriptor made no write progress",
            )
        view = view[written:]


def _require_supported_host() -> None:
    if sys.platform != "linux" or platform.machine() != "x86_64":
        raise PrepareSourceError(
            "LOCAL_UNSAFE", "local source acquisition requires Linux x86_64 openat2",
        )
