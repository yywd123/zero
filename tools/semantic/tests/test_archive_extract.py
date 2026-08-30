from __future__ import annotations

import hashlib
import io
import errno
import fcntl
import os
import signal
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest import mock


SEMANTIC_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SEMANTIC_DIR))

import archive_extract  # noqa: E402
from archive_extract import ExtractionError, extract_archive  # noqa: E402
from archive_inventory import InventoryError  # noqa: E402


def _directory(name: str) -> tuple[tarfile.TarInfo, None]:
    member = tarfile.TarInfo(name)
    member.type = tarfile.DIRTYPE
    member.mode = 0o755
    return member, None


def _file(name: str, data: bytes, mode: int = 0o644) -> tuple[tarfile.TarInfo, bytes]:
    member = tarfile.TarInfo(name)
    member.mode = mode
    member.size = len(data)
    return member, data


def _symlink(name: str, target: str) -> tuple[tarfile.TarInfo, None]:
    member = tarfile.TarInfo(name)
    member.type = tarfile.SYMTYPE
    member.linkname = target
    return member, None


def _write_archive(path: Path, members: list[tuple[tarfile.TarInfo, bytes | None]]) -> None:
    with tarfile.open(path, "w:xz", format=tarfile.PAX_FORMAT) as archive:
        for member, data in members:
            archive.addfile(member, None if data is None else io.BytesIO(data))


def _identity(path: Path) -> tuple[int, str]:
    data = path.read_bytes()
    return len(data), hashlib.sha256(data).hexdigest()


class ArchiveExtractionTests(unittest.TestCase):
    def test_extracts_files_directories_and_symlinks_with_normalized_modes(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [
                _directory("llvm/"),
                _directory("llvm/bin/"),
                _file("llvm/bin/clang-20", b"compiler", 0o755),
                _symlink("llvm/bin/clang", "clang-20"),
                _file("llvm/LICENSE.txt", b"license"),
            ])
            size, digest = _identity(archive)
            report = extract_archive(
                archive, root, "extracted", expected_size=size, expected_sha256=digest)
            extracted = root / "extracted" / "llvm"
            self.assertEqual(report["status"], "PASS")
            self.assertEqual((extracted / "bin/clang-20").read_bytes(), b"compiler")
            self.assertEqual(os.readlink(extracted / "bin/clang"), "clang-20")
            self.assertEqual((extracted / "bin/clang").read_bytes(), b"compiler")
            self.assertEqual(stat_mode(extracted / "bin/clang-20"), 0o555)
            self.assertEqual(stat_mode(extracted / "LICENSE.txt"), 0o444)
            self.assertEqual(stat_mode(extracted), 0o555)

    def test_implied_directories_are_created(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/bin/clang", b"x", 0o755)])
            size, digest = _identity(archive)
            report = extract_archive(
                archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertEqual(report["implied_directory_count"], 2)
            self.assertEqual((root / "extracted/llvm/bin/clang").read_bytes(), b"x")

    def test_existing_destination_is_never_overwritten(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            destination = root / "extracted"
            destination.mkdir()
            marker = destination / "marker"
            marker.write_bytes(b"keep")
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(ExtractionError, "destination already exists"):
                extract_archive(
                    archive, root, destination.name, expected_size=size, expected_sha256=digest)
            self.assertEqual(marker.read_bytes(), b"keep")

    def test_unsafe_archive_is_rejected_before_destination_creation(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_file("../escape", b"x")])
            size, digest = _identity(archive)
            with self.assertRaises(InventoryError):
                extract_archive(
                    archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / "extracted").exists())
            self.assertFalse((root.parent / "escape").exists())

    def test_write_failure_removes_the_entire_destination(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/bin/clang", b"content", 0o755)])
            size, digest = _identity(archive)
            original_write_file = archive_extract._AnchoredFileSink.write_file

            def fail_after_partial_member_write(
                    sink: archive_extract._AnchoredFileSink, data: bytes) -> None:
                original_write_file(sink, data[:1])
                raise ExtractionError("injected member write failure")

            fd_count = len(os.listdir("/proc/self/fd"))
            with mock.patch.object(
                    archive_extract._AnchoredFileSink, "write_file",
                    autospec=True, side_effect=fail_after_partial_member_write):
                with self.assertRaisesRegex(ExtractionError, "injected member write failure"):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / "extracted").exists())
            self.assertFalse(any(path.name.startswith(".zero-semantic-extract-")
                                 for path in root.iterdir()))
            self.assertEqual(len(os.listdir("/proc/self/fd")), fd_count)

    def test_destination_parent_symlink_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            actual_parent = root / "actual"
            actual_parent.mkdir()
            parent_link = root / "parent-link"
            parent_link.symlink_to(actual_parent.name)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(ExtractionError, "destination parent"):
                extract_archive(
                    archive, parent_link, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((actual_parent / "extracted").exists())

    def test_intermediate_destination_parent_symlink_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            actual = root / "actual"
            parent = actual / "parent"
            parent.mkdir(parents=True)
            via = root / "via"
            via.symlink_to(actual.name)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(ExtractionError, "parent component"):
                extract_archive(
                    archive, via / "parent", "extracted",
                    expected_size=size, expected_sha256=digest)
            self.assertFalse((parent / "extracted").exists())

    def test_symlink_bytes_are_derived_from_the_canonical_target(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [
                _directory("llvm/"),
                _directory("llvm/bin/"),
                _directory("llvm/lib/"),
                _file("llvm/lib/tool", b"x"),
                _symlink("llvm/bin/tool", "./../lib/tool"),
            ])
            size, digest = _identity(archive)
            extract_archive(
                archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertEqual(
                os.readlink(root / "extracted/llvm/bin/tool"),
                "../lib/tool",
            )

    def test_symlink_component_followed_by_dotdot_cannot_escape_root(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [
                _directory("llvm/"),
                _directory("llvm/x/"),
                _file("llvm/escape", b"inside"),
                _symlink("llvm/x/d", ".."),
                _symlink("llvm/b", "x/d/../../escape"),
            ])
            size, digest = _identity(archive)
            extract_archive(
                archive, root, "extracted", expected_size=size, expected_sha256=digest)
            link = root / "extracted/llvm/b"
            self.assertEqual(os.readlink(link), "escape")
            self.assertEqual(link.resolve(), root / "extracted/llvm/escape")

    def test_staging_open_failure_removes_created_directory(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            original_open = os.open

            def injected_open(path: Any, flags: int, *args: Any, **kwargs: Any) -> int:
                if path == ".zero-semantic-extract-fixed":
                    raise OSError(errno.EMFILE, "injected")
                return original_open(path, flags, *args, **kwargs)

            with mock.patch.object(archive_extract.secrets, "token_hex", return_value="fixed"), \
                    mock.patch.object(archive_extract.os, "open", side_effect=injected_open):
                with self.assertRaises(OSError):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / ".zero-semantic-extract-fixed").exists())

    def test_staging_mkdir_effect_then_exception_is_cleaned(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            original_mkdir = os.mkdir

            def injected_mkdir(path: Any, mode: int = 0o777, *, dir_fd: int | None = None) -> None:
                original_mkdir(path, mode, dir_fd=dir_fd)
                if path == ".zero-semantic-extract-fixed":
                    raise KeyboardInterrupt("injected after effect")

            with mock.patch.object(archive_extract.secrets, "token_hex", return_value="fixed"), \
                    mock.patch.object(archive_extract.os, "mkdir", side_effect=injected_mkdir):
                with self.assertRaises(KeyboardInterrupt):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / ".zero-semantic-extract-fixed").exists())

    def test_staging_replacement_is_detected_and_anchored_contents_are_cleared(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/bin/tool", b"payload", 0o755)])
            size, digest = _identity(archive)
            original_create_directories = archive_extract._create_directories

            def replace_staging(root_fd: int, entries: tuple[dict[str, object], ...]) -> None:
                original_create_directories(root_fd, entries)
                staging = root / ".zero-semantic-extract-fixed"
                staging.rename(root / "moved")
                staging.mkdir()

            with mock.patch.object(archive_extract.secrets, "token_hex", return_value="fixed"), \
                    mock.patch.object(
                        archive_extract, "_create_directories", side_effect=replace_staging):
                with self.assertRaisesRegex(ExtractionError, "cleanup also failed"):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / "extracted").exists())
            self.assertEqual(list((root / "moved").iterdir()), [])

    def test_cleanup_rewinds_directory_fd_before_each_scan(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "child").mkdir()
            (root / "child/file").write_bytes(b"x")
            root_fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
            try:
                self.assertEqual(os.listdir(root_fd), ["child"])
                archive_extract._clear_directory(root_fd)
            finally:
                os.close(root_fd)
            self.assertEqual(list(root.iterdir()), [])

    def test_archive_mutation_during_snapshot_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/bin/tool", b"payload", 0o755)])
            size, digest = _identity(archive)
            original_write_all = archive_extract._write_all
            mutated = False

            def mutate_source(fd: int, data: bytes) -> None:
                nonlocal mutated
                original_write_all(fd, data)
                if not mutated:
                    mutated = True
                    archive.write_bytes(archive.read_bytes() + b"changed")

            with mock.patch.object(archive_extract, "_write_all", side_effect=mutate_source):
                with self.assertRaisesRegex(ExtractionError, "archive (changed|grew)"):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / "extracted").exists())

    def test_destination_parent_requires_private_mode(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            root.chmod(0o755)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(ExtractionError, "exact mode 0700"):
                extract_archive(
                    archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / "extracted").exists())

    def test_destination_parent_lock_contention_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            lock_fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
            try:
                fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                with self.assertRaisesRegex(ExtractionError, "already in use"):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            finally:
                os.close(lock_fd)
            self.assertFalse((root / "extracted").exists())

    def test_destination_race_is_not_overwritten(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            original_rename = archive_extract._rename_noreplace

            def create_competing_destination(parent_fd: int, source: str, destination: str) -> None:
                os.mkdir(destination, dir_fd=parent_fd)
                destination_fd = os.open(
                    destination,
                    os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
                    dir_fd=parent_fd,
                )
                try:
                    marker_fd = os.open(
                        "marker", os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600,
                        dir_fd=destination_fd,
                    )
                    os.close(marker_fd)
                finally:
                    os.close(destination_fd)
                original_rename(parent_fd, source, destination)

            with mock.patch.object(
                    archive_extract, "_rename_noreplace",
                    side_effect=create_competing_destination):
                with self.assertRaisesRegex(ExtractionError, "without overwrite"):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertTrue((root / "extracted/marker").exists())

    def test_syncfs_failure_removes_staging(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/bin/tool", b"payload", 0o755)])
            size, digest = _identity(archive)
            with mock.patch.object(
                    archive_extract, "_sync_filesystem",
                    side_effect=ExtractionError("injected syncfs failure")):
                with self.assertRaisesRegex(ExtractionError, "injected syncfs failure"):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / "extracted").exists())
            self.assertFalse(any(path.name.startswith(".zero-semantic-extract-")
                                 for path in root.iterdir()))

    def test_parent_fsync_failure_after_rename_rolls_back(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/bin/tool", b"payload", 0o755)])
            size, digest = _identity(archive)
            original_rename = archive_extract._rename_noreplace
            original_fsync = os.fsync
            renamed = False
            failed = False

            def observe_rename(parent_fd: int, source: str, destination: str) -> None:
                nonlocal renamed
                original_rename(parent_fd, source, destination)
                renamed = True

            def fail_first_parent_fsync(fd: int) -> None:
                nonlocal failed
                if (renamed and not failed
                        and os.fstat(fd).st_ino == root.stat().st_ino):
                    failed = True
                    raise OSError(errno.EIO, "injected parent fsync failure")
                original_fsync(fd)

            with mock.patch.object(
                    archive_extract, "_rename_noreplace", side_effect=observe_rename), \
                    mock.patch.object(archive_extract.os, "fsync", side_effect=fail_first_parent_fsync):
                with self.assertRaisesRegex(OSError, "injected parent fsync failure"):
                    extract_archive(
                        archive, root, "extracted", expected_size=size, expected_sha256=digest)
            self.assertFalse((root / "extracted").exists())

    def test_pending_interrupt_signals_cannot_roll_back_committed_tree(self) -> None:
        for signum in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(signum=signum), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                archive = root / "fixture.tar.xz"
                _write_archive(archive, [_file("llvm/bin/tool", b"payload", 0o755)])
                size, digest = _identity(archive)
                original_handler = signal.getsignal(signum)
                original_rename = archive_extract._rename_noreplace

                def raise_interrupt(observed_signum: int, _frame: object) -> None:
                    raise archive_extract.ExtractionInterrupted(
                        f"injected pending signal {observed_signum}")

                def rename_then_signal(
                        parent_fd: int, source: str, destination: str) -> None:
                    original_rename(parent_fd, source, destination)
                    os.kill(os.getpid(), signum)

                signal.signal(signum, raise_interrupt)
                try:
                    with mock.patch.object(
                            archive_extract, "_rename_noreplace", side_effect=rename_then_signal):
                        with self.assertRaisesRegex(
                                archive_extract.ExtractionInterrupted,
                                "injected pending signal"):
                            extract_archive(
                                archive, root, "extracted",
                                expected_size=size, expected_sha256=digest)
                finally:
                    signal.signal(signum, original_handler)
                self.assertEqual(
                    (root / "extracted/llvm/bin/tool").read_bytes(), b"payload")


def stat_mode(path: Path) -> int:
    return path.stat().st_mode & 0o777


if __name__ == "__main__":
    unittest.main()
