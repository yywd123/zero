from __future__ import annotations

import argparse
import ctypes
import fcntl
import hashlib
import os
import posixpath
import secrets
import signal
import stat
import sys
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))

from archive_inventory import (
    LLVM_ARCHIVE_SHA256,
    LLVM_ARCHIVE_SIZE,
    ArchiveInspection,
    InventoryBudget,
    InventoryError,
    _inspect_archive_fd,
)
from contract import ContractError, canonical_json_bytes


RAW_COPY_BYTES = 1024 * 1024
RENAME_NOREPLACE = 1
INTERRUPT_SIGNALS = {signal.SIGINT, signal.SIGTERM}


class ExtractionError(ValueError):
    pass


class ExtractionInterrupted(ExtractionError):
    pass


class _InterruptScope:
    def __init__(self) -> None:
        self._previous_handlers: dict[int, Any] = {}
        self._active = False

    @staticmethod
    def _interrupted(signum: int, _frame: object) -> None:
        raise ExtractionInterrupted(f"received signal {signum}")

    def __enter__(self) -> _InterruptScope:
        for signum in INTERRUPT_SIGNALS:
            self._previous_handlers[signum] = signal.signal(signum, self._interrupted)
        self._active = True
        return self

    def restore(self) -> None:
        if not self._active:
            return
        previous_mask = signal.pthread_sigmask(signal.SIG_BLOCK, INTERRUPT_SIGNALS)
        try:
            for signum, handler in self._previous_handlers.items():
                signal.signal(signum, handler)
            self._active = False
        finally:
            signal.pthread_sigmask(signal.SIG_SETMASK, previous_mask)

    def __exit__(self, _type: object, _value: object, _traceback: object) -> None:
        self.restore()


def _validate_destination_name(name: str) -> None:
    if not name or name in {".", ".."} or "/" in name or "\0" in name or "\\" in name:
        raise ExtractionError("destination name must be one normalized path component")
    encoded = name.encode("utf-8")
    if len(encoded) > 255:
        raise ExtractionError("destination name exceeds 255 UTF-8 bytes")
    if any(ord(character) < 0x20 or ord(character) == 0x7F for character in name):
        raise ExtractionError("destination name contains control characters")


def _open_directory_path(path: Path) -> int:
    if ".." in path.parts:
        raise ExtractionError("destination parent path contains '..'")
    start = Path("/") if path.is_absolute() else Path(".")
    try:
        current = os.open(start, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW)
    except OSError as error:
        raise ExtractionError(f"cannot open destination path anchor: {error}") from error
    parts = path.parts[1:] if path.is_absolute() else path.parts
    try:
        for part in parts:
            if part in {"", ".", "/"}:
                continue
            try:
                next_fd = os.open(
                    part,
                    os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
                    dir_fd=current,
                )
            except OSError as error:
                raise ExtractionError(
                    f"destination parent component is not an ordinary directory: {part}: {error}") from error
            os.close(current)
            current = next_fd
        observed = os.fstat(current)
        if observed.st_uid != os.geteuid() or stat.S_IMODE(observed.st_mode) != 0o700:
            raise ExtractionError("destination parent must be owned by euid with exact mode 0700")
        try:
            fcntl.flock(current, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            raise ExtractionError(f"destination parent is already in use: {error}") from error
        return current
    except BaseException:
        os.close(current)
        raise


def _verify_parent_path_binding(path: Path, parent_identity: tuple[int, int]) -> None:
    if ".." in path.parts:
        raise ExtractionError("destination parent path contains '..'")
    start = Path("/") if path.is_absolute() else Path(".")
    current = os.open(start, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW)
    parts = path.parts[1:] if path.is_absolute() else path.parts
    try:
        for part in parts:
            if part in {"", ".", "/"}:
                continue
            next_fd = os.open(
                part,
                os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
                dir_fd=current,
            )
            os.close(current)
            current = next_fd
        if _directory_identity(current) != parent_identity:
            raise ExtractionError("destination parent path no longer refers to the anchored directory")
    except OSError as error:
        raise ExtractionError(f"cannot revalidate destination parent path: {error}") from error
    finally:
        os.close(current)


def _open_archive_source(path: Path) -> tuple[int, tuple[int, int, int, int, int, int]]:
    if not hasattr(os, "O_PATH"):
        raise ExtractionError("platform does not provide O_PATH")
    try:
        path_fd = os.open(path, os.O_PATH | os.O_CLOEXEC | os.O_NOFOLLOW)
    except OSError as error:
        raise ExtractionError(f"cannot open archive without following symlinks: {error}") from error
    read_fd: int | None = None
    try:
        observed = os.fstat(path_fd)
        if not stat.S_ISREG(observed.st_mode):
            raise ExtractionError("archive is not an ordinary file")
        snapshot = (
            observed.st_dev,
            observed.st_ino,
            observed.st_size,
            observed.st_mtime_ns,
            observed.st_ctime_ns,
            observed.st_mode,
        )
        read_fd = os.open(f"/proc/self/fd/{path_fd}", os.O_RDONLY | os.O_CLOEXEC)
        reopened = os.fstat(read_fd)
        if (reopened.st_dev, reopened.st_ino, reopened.st_size, reopened.st_mtime_ns,
                reopened.st_ctime_ns, reopened.st_mode) != snapshot:
            raise ExtractionError("archive read fd differs from verified inode")
        return read_fd, snapshot
    except BaseException:
        if read_fd is not None:
            os.close(read_fd)
        raise
    finally:
        os.close(path_fd)


def _write_all(fd: int, data: bytes) -> None:
    offset = 0
    while offset < len(data):
        try:
            written = os.write(fd, data[offset:])
        except OSError as error:
            raise ExtractionError(f"file write failed: {error}") from error
        if written <= 0:
            raise ExtractionError("file write made no progress")
        offset += written


def _snapshot_archive(
        archive_path: Path,
        parent_fd: int,
        expected_size: int,
        expected_sha256: str) -> int:
    if not hasattr(os, "O_TMPFILE"):
        raise ExtractionError("platform does not provide O_TMPFILE")
    source_fd, source_snapshot = _open_archive_source(archive_path)
    temporary_fd: int | None = None
    read_snapshot_fd: int | None = None
    try:
        if source_snapshot[2] != expected_size:
            raise ExtractionError(
                f"archive size mismatch: expected={expected_size} observed={source_snapshot[2]}")
        try:
            temporary_fd = os.open(
                ".",
                os.O_TMPFILE | os.O_RDWR | os.O_CLOEXEC,
                0o400,
                dir_fd=parent_fd,
            )
        except OSError as error:
            raise ExtractionError(f"cannot create anonymous archive snapshot: {error}") from error
        digest = hashlib.sha256()
        copied = 0
        while True:
            data = os.read(source_fd, RAW_COPY_BYTES)
            if not data:
                break
            if copied > expected_size - len(data):
                raise ExtractionError("archive grew beyond expected size while snapshotting")
            _write_all(temporary_fd, data)
            digest.update(data)
            copied += len(data)
        observed_source = os.fstat(source_fd)
        if (observed_source.st_dev, observed_source.st_ino, observed_source.st_size,
                observed_source.st_mtime_ns, observed_source.st_ctime_ns,
                observed_source.st_mode) != source_snapshot:
            raise ExtractionError("archive changed while creating anonymous snapshot")
        observed_sha256 = digest.hexdigest()
        if copied != expected_size or observed_sha256 != expected_sha256:
            raise ExtractionError(
                "archive snapshot identity mismatch: "
                f"expected_size={expected_size} observed_size={copied} "
                f"expected_sha256={expected_sha256} observed_sha256={observed_sha256}")
        os.fsync(temporary_fd)
        os.fchmod(temporary_fd, 0o400)
        os.fsync(temporary_fd)
        read_snapshot_fd = os.open(
            f"/proc/self/fd/{temporary_fd}", os.O_RDONLY | os.O_CLOEXEC)
        if os.fstat(read_snapshot_fd).st_ino != os.fstat(temporary_fd).st_ino:
            raise ExtractionError("read-only snapshot fd refers to a different inode")
        os.close(temporary_fd)
        temporary_fd = None
        return read_snapshot_fd
    except BaseException:
        if read_snapshot_fd is not None:
            os.close(read_snapshot_fd)
        raise
    finally:
        if temporary_fd is not None:
            os.close(temporary_fd)
        os.close(source_fd)


def _open_parent(root_fd: int, path: str) -> tuple[int, str]:
    parts = path.split("/")
    current = os.dup(root_fd)
    try:
        for part in parts[:-1]:
            next_fd = os.open(
                part,
                os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
                dir_fd=current,
            )
            os.close(current)
            current = next_fd
        return current, parts[-1]
    except BaseException:
        os.close(current)
        raise


def _directory_identity(fd: int) -> tuple[int, int]:
    observed = os.fstat(fd)
    return observed.st_dev, observed.st_ino


def _verify_name_binding(parent_fd: int, name: str, root_identity: tuple[int, int]) -> None:
    try:
        observed = os.stat(name, dir_fd=parent_fd, follow_symlinks=False)
    except OSError as error:
        raise ExtractionError(f"staging directory binding is unavailable: {error}") from error
    if not stat.S_ISDIR(observed.st_mode) or (observed.st_dev, observed.st_ino) != root_identity:
        raise ExtractionError("staging directory name no longer refers to the anchored root")


def _create_directories(root_fd: int, entries: tuple[dict[str, object], ...]) -> None:
    directories = sorted(
        (str(entry["path"]) for entry in entries if entry["kind"] == "DIRECTORY"),
        key=lambda path: (path.count("/"), path),
    )
    for path in directories:
        parent_fd, name = _open_parent(root_fd, path)
        try:
            os.mkdir(name, 0o700, dir_fd=parent_fd)
        except OSError as error:
            raise ExtractionError(f"cannot create directory without overwrite: {path}: {error}") from error
        finally:
            os.close(parent_fd)


class _AnchoredFileSink:
    def __init__(self, root_fd: int, entries: tuple[dict[str, object], ...]) -> None:
        self._root_fd = root_fd
        self._expected = {
            str(entry["path"]): entry for entry in entries if entry["kind"] == "FILE"
        }
        self._seen: set[str] = set()
        self._fd: int | None = None
        self._path: str | None = None
        self._expected_size = 0
        self._written = 0
        self._mode = 0

    def begin_file(self, path: str, mode: str, size: int) -> None:
        if self._fd is not None:
            raise ExtractionError("previous file was not closed")
        expected = self._expected.get(path)
        if expected is None or expected["mode"] != mode or expected["size"] != size:
            raise ExtractionError(f"file metadata differs from inspected snapshot: {path}")
        if path in self._seen:
            raise ExtractionError(f"file was written more than once: {path}")
        parent_fd, name = _open_parent(self._root_fd, path)
        try:
            self._fd = os.open(
                name,
                os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW,
                0o400,
                dir_fd=parent_fd,
            )
        except OSError as error:
            raise ExtractionError(f"cannot create file without overwrite: {path}: {error}") from error
        finally:
            os.close(parent_fd)
        self._path = path
        self._expected_size = size
        self._written = 0
        self._mode = int(mode, 8)

    def write_file(self, data: bytes) -> None:
        if self._fd is None or self._written > self._expected_size - len(data):
            raise ExtractionError(f"file payload exceeds inspected size: {self._path}")
        _write_all(self._fd, data)
        self._written += len(data)

    def finish_file(self, content_identity: str) -> None:
        if self._fd is None or self._written != self._expected_size:
            raise ExtractionError(
                f"file payload size differs from inspection: {self._path}: "
                f"expected={self._expected_size} observed={self._written}")
        path = self._path
        assert path is not None
        if self._expected[path]["content_identity"] != content_identity:
            raise ExtractionError(f"file content identity differs from inspection: {path}")
        fd = self._fd
        try:
            os.fchmod(fd, self._mode)
        except OSError as error:
            raise ExtractionError(f"cannot finalize file {path}: {error}") from error
        finally:
            os.close(fd)
            self._fd = None
        self._seen.add(path)
        self._path = None

    def abort_file(self) -> None:
        fd = self._fd
        self._fd = None
        if fd is not None:
            os.close(fd)
        self._path = None

    def verify_complete(self) -> None:
        if self._fd is not None or self._seen != set(self._expected):
            missing = sorted(set(self._expected) - self._seen)
            raise ExtractionError(f"ordinary file extraction is incomplete: {missing[:8]}")


def _create_symlinks(root_fd: int, inspection: ArchiveInspection) -> None:
    entries_by_path = {str(entry["path"]): entry for entry in inspection.entries}
    pending = {
        str(entry["path"]): str(entry["link_target"])
        for entry in inspection.entries if entry["kind"] == "SYMLINK"
    }
    created: set[str] = set()
    while pending:
        progress = False
        for path in sorted(list(pending)):
            resolved_target = pending[path]
            target_entry = entries_by_path[resolved_target]
            if target_entry["kind"] == "SYMLINK" and resolved_target not in created:
                continue
            parent_fd, name = _open_parent(root_fd, path)
            parent_path = path.rsplit("/", 1)[0] if "/" in path else "."
            link_bytes = posixpath.relpath(resolved_target, parent_path)
            try:
                os.symlink(link_bytes, name, dir_fd=parent_fd)
            except OSError as error:
                raise ExtractionError(
                    f"cannot create symlink without overwrite: {path}: {error}") from error
            finally:
                os.close(parent_fd)
            created.add(path)
            del pending[path]
            progress = True
        if not progress:
            raise ExtractionError("symlink dependency graph did not make progress")


def _finalize_directories(root_fd: int, entries: tuple[dict[str, object], ...]) -> None:
    directories = sorted(
        (str(entry["path"]) for entry in entries if entry["kind"] == "DIRECTORY"),
        key=lambda path: (-path.count("/"), path),
    )
    for path in directories:
        parent_fd, name = _open_parent(root_fd, path)
        try:
            directory_fd = os.open(
                name,
                os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
                dir_fd=parent_fd,
            )
            try:
                os.fchmod(directory_fd, 0o555)
            finally:
                os.close(directory_fd)
        except OSError as error:
            raise ExtractionError(f"cannot finalize directory {path}: {error}") from error
        finally:
            os.close(parent_fd)


def _clear_directory(directory_fd: int) -> None:
    os.fchmod(directory_fd, 0o700)
    while True:
        os.lseek(directory_fd, 0, os.SEEK_SET)
        names = os.listdir(directory_fd)
        if not names:
            return
        for name in names:
            observed = os.stat(name, dir_fd=directory_fd, follow_symlinks=False)
            if stat.S_ISDIR(observed.st_mode):
                child_fd = os.open(
                    name,
                    os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
                    dir_fd=directory_fd,
                )
                try:
                    _clear_directory(child_fd)
                finally:
                    os.close(child_fd)
                os.rmdir(name, dir_fd=directory_fd)
            else:
                os.unlink(name, dir_fd=directory_fd)


def _cleanup_destination(
        parent_fd: int,
        root_fd: int,
        name: str,
        root_identity: tuple[int, int]) -> None:
    binding_error: BaseException | None = None
    try:
        _verify_name_binding(parent_fd, name, root_identity)
    except BaseException as error:
        binding_error = error
    _clear_directory(root_fd)
    if binding_error is not None:
        raise ExtractionError(
            f"anchored root contents were cleared but its directory name was moved: {binding_error}") \
            from binding_error
    os.rmdir(name, dir_fd=parent_fd)
    os.fsync(parent_fd)


def _cleanup_unopened_staging(parent_fd: int, name: str) -> None:
    try:
        directory_fd = os.open(
            name,
            os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
            dir_fd=parent_fd,
        )
    except FileNotFoundError:
        return
    try:
        if os.listdir(directory_fd):
            raise ExtractionError("unopened staging directory is not empty")
    finally:
        os.close(directory_fd)
    os.rmdir(name, dir_fd=parent_fd)


def _rename_noreplace(parent_fd: int, source: str, destination: str) -> None:
    libc = ctypes.CDLL(None, use_errno=True)
    renameat2 = getattr(libc, "renameat2", None)
    if renameat2 is None:
        raise ExtractionError("host libc does not provide renameat2")
    renameat2.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p,
                          ctypes.c_uint]
    renameat2.restype = ctypes.c_int
    if renameat2(
            parent_fd,
            os.fsencode(source),
            parent_fd,
            os.fsencode(destination),
            RENAME_NOREPLACE) != 0:
        observed_errno = ctypes.get_errno()
        raise ExtractionError(
            f"cannot atomically publish destination without overwrite: "
            f"{os.strerror(observed_errno)}")


def _sync_filesystem(fd: int) -> None:
    libc = ctypes.CDLL(None, use_errno=True)
    syncfs = getattr(libc, "syncfs", None)
    if syncfs is None:
        raise ExtractionError("host libc does not provide syncfs")
    syncfs.argtypes = [ctypes.c_int]
    syncfs.restype = ctypes.c_int
    if syncfs(fd) != 0:
        observed_errno = ctypes.get_errno()
        raise ExtractionError(f"filesystem writeback failed: {os.strerror(observed_errno)}")


def _reports_match(first: ArchiveInspection, second: ArchiveInspection) -> bool:
    fields = (
        "archive_sha256",
        "archive_size",
        "llvm_tree_content_identity",
        "member_count",
        "tree_entry_count",
        "expanded_file_bytes",
    )
    return all(first.report[field] == second.report[field] for field in fields) \
        and first.entries == second.entries


def _extract_archive_transaction(
        archive_path: Path,
        destination_parent: Path,
        destination_name: str,
        *,
        expected_size: int,
        expected_sha256: str,
        budget: InventoryBudget,
        interrupt_scope: _InterruptScope) -> dict[str, object]:
    _validate_destination_name(destination_name)
    parent_fd = _open_directory_path(destination_parent)
    parent_identity = _directory_identity(parent_fd)
    snapshot_fd: int | None = None
    root_fd: int | None = None
    staging_name: str | None = None
    current_name: str | None = None
    root_identity: tuple[int, int] | None = None
    committed = False
    try:
        try:
            os.stat(destination_name, dir_fd=parent_fd, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            raise ExtractionError("destination already exists")
        snapshot_fd = _snapshot_archive(
            archive_path, parent_fd, expected_size, expected_sha256)
        inspection = _inspect_archive_fd(
            snapshot_fd,
            expected_size=expected_size,
            expected_sha256=expected_sha256,
            budget=budget,
        )
        staging_name = f".zero-semantic-extract-{secrets.token_hex(16)}"
        try:
            os.stat(staging_name, dir_fd=parent_fd, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            raise ExtractionError("random staging name already exists")
        try:
            os.mkdir(staging_name, 0o700, dir_fd=parent_fd)
        except BaseException as error:
            try:
                _cleanup_unopened_staging(parent_fd, staging_name)
            except BaseException as cleanup_error:
                raise ExtractionError(
                    f"cannot create staging root ({error}); cleanup also failed: {cleanup_error}") \
                    from error
            raise
        current_name = staging_name
        try:
            root_fd = os.open(
                staging_name,
                os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
                dir_fd=parent_fd,
            )
        except BaseException as error:
            try:
                os.rmdir(staging_name, dir_fd=parent_fd)
            except BaseException as cleanup_error:
                raise ExtractionError(
                    f"cannot open staging root ({error}); cleanup also failed: {cleanup_error}") from error
            current_name = None
            raise
        root_identity = _directory_identity(root_fd)
        _verify_name_binding(parent_fd, staging_name, root_identity)
        _create_directories(root_fd, inspection.entries)
        sink = _AnchoredFileSink(root_fd, inspection.entries)
        extracted = _inspect_archive_fd(
            snapshot_fd,
            expected_size=expected_size,
            expected_sha256=expected_sha256,
            budget=budget,
            file_sink=sink,
        )
        sink.verify_complete()
        if not _reports_match(inspection, extracted):
            raise ExtractionError("archive snapshot inspection changed during extraction")
        _verify_name_binding(parent_fd, staging_name, root_identity)
        _create_symlinks(root_fd, inspection)
        _finalize_directories(root_fd, inspection.entries)
        os.fchmod(root_fd, 0o555)
        _sync_filesystem(root_fd)
        _verify_name_binding(parent_fd, staging_name, root_identity)
        _verify_parent_path_binding(destination_parent, parent_identity)
        previous_mask = signal.pthread_sigmask(signal.SIG_BLOCK, INTERRUPT_SIGNALS)
        try:
            _rename_noreplace(parent_fd, staging_name, destination_name)
            current_name = destination_name
            _verify_name_binding(parent_fd, destination_name, root_identity)
            os.fsync(parent_fd)
            _verify_name_binding(parent_fd, destination_name, root_identity)
            _verify_parent_path_binding(destination_parent, parent_identity)
            committed = True
            interrupt_scope.restore()
        finally:
            signal.pthread_sigmask(signal.SIG_SETMASK, previous_mask)
        return {
            "archive_sha256": expected_sha256,
            "archive_size": expected_size,
            "authoritative": False,
            "diagnostic_format": "zero.semantic.archive-extraction-diagnostic.experimental",
            "directory_count": inspection.report["directory_count"],
            "file_count": inspection.report["file_count"],
            "implied_directory_count": inspection.report["implied_directory_count"],
            "llvm_tree_content_identity": inspection.report["llvm_tree_content_identity"],
            "status": "PASS",
            "symlink_count": inspection.report["symlink_count"],
            "tree_entry_count": inspection.report["tree_entry_count"],
        }
    except BaseException as error:
        cleanup_error: BaseException | None = None
        if (not committed and root_fd is not None and current_name is not None
                and root_identity is not None):
            previous_mask = signal.pthread_sigmask(signal.SIG_BLOCK, INTERRUPT_SIGNALS)
            try:
                _cleanup_destination(parent_fd, root_fd, current_name, root_identity)
            except BaseException as observed_cleanup_error:
                cleanup_error = observed_cleanup_error
            finally:
                signal.pthread_sigmask(signal.SIG_SETMASK, previous_mask)
        if cleanup_error is not None:
            raise ExtractionError(
                f"extraction failed ({error}); destination cleanup also failed: {cleanup_error}") from error
        raise
    finally:
        if root_fd is not None:
            os.close(root_fd)
        if snapshot_fd is not None:
            os.close(snapshot_fd)
        os.close(parent_fd)


def extract_archive(
        archive_path: Path,
        destination_parent: Path,
        destination_name: str,
        *,
        expected_size: int,
        expected_sha256: str,
        budget: InventoryBudget = InventoryBudget()) -> dict[str, object]:
    with _InterruptScope() as interrupt_scope:
        return _extract_archive_transaction(
            archive_path,
            destination_parent,
            destination_name,
            expected_size=expected_size,
            expected_sha256=expected_sha256,
            budget=budget,
            interrupt_scope=interrupt_scope,
        )


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Non-authoritative anchored LLVM archive extractor")
    parser.add_argument("archive", type=Path)
    parser.add_argument("destination_parent", type=Path)
    parser.add_argument("destination_name")
    parser.add_argument("--expected-size", type=int, default=LLVM_ARCHIVE_SIZE)
    parser.add_argument("--expected-sha256", default=LLVM_ARCHIVE_SHA256)
    return parser


def main(argv: list[str] | None = None) -> int:
    if not sys.flags.isolated or not sys.flags.no_site:
        print("archive extraction error: CLI requires CPython isolated mode with -I -S", file=sys.stderr)
        return 2
    arguments = _parser().parse_args(argv)
    try:
        report = extract_archive(
            arguments.archive,
            arguments.destination_parent,
            arguments.destination_name,
            expected_size=arguments.expected_size,
            expected_sha256=arguments.expected_sha256,
        )
        sys.stdout.buffer.write(canonical_json_bytes(report) + b"\n")
        return 0
    except (ContractError, ExtractionError, InventoryError, OSError) as error:
        print(f"archive extraction error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
