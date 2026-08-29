from __future__ import annotations

import hashlib
import errno
import os
import platform
import socket
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import prepare_model
import prepare_sources
import prepare_store


CONTENT = b"exact local source candidate"


def identity(content: bytes = CONTENT) -> prepare_model.ResourceIdentity:
    return prepare_model.ResourceIdentity(hashlib.sha256(content).hexdigest(), len(content))


@unittest.skipUnless(platform.system() == "Linux" and platform.machine() == "x86_64",
                     "local acquisition requires Linux x86_64 openat2")
class PrepareSourceTests(unittest.TestCase):
    def copy(self, root: Path, source: prepare_model.SourceDescriptor,
             expected: prepare_model.ResourceIdentity) -> bytes:
        root_fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
        staging_fd, _path = tempfile.mkstemp(dir=root)
        try:
            prepare_sources.copy_source_candidate(
                source, expected, staging_fd, project_root_fd=root_fd,
            )
            os.lseek(staging_fd, 0, os.SEEK_SET)
            return os.read(staging_fd, expected.size + 1)
        finally:
            os.close(staging_fd)
            os.close(root_fd)

    def test_copies_unicode_project_and_absolute_sources_with_normal_atime_flags(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "固件 输入.fd"
            path.write_bytes(CONTENT)
            project = prepare_model.SourceDescriptor(
                "CONFIG", "project", "project:固件 输入.fd",
            )
            external = prepare_model.SourceDescriptor(
                "CLI", "file", "file://" + str(path),
            )
            self.assertEqual(self.copy(root, project, identity()), CONTENT)
            self.assertEqual(self.copy(root, external, identity()), CONTENT)

    def test_external_source_does_not_require_noatime(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "source.fd"
            path.write_bytes(CONTENT)
            ordinary = os.open(path, os.O_RDONLY | os.O_CLOEXEC)
            self.addCleanup(os.close, ordinary)
            source = prepare_model.SourceDescriptor("CLI", "file", "file://" + str(path))
            with mock.patch.object(prepare_sources, "_open_source",
                                   side_effect=lambda *_args: os.dup(ordinary)):
                self.assertEqual(self.copy(root, source, identity()), CONTENT)

    def test_rejects_symlink_fifo_wrong_identity_and_source_change(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            target = root / "target.fd"
            target.write_bytes(CONTENT)
            (root / "link.fd").symlink_to(target)
            os.mkfifo(root / "pipe", 0o600)
            for locator in ("project:link.fd", "project:pipe"):
                with self.subTest(locator=locator), self.assertRaises(prepare_sources.PrepareSourceError):
                    self.copy(root, prepare_model.SourceDescriptor("CONFIG", "project", locator),
                              identity())
            source = prepare_model.SourceDescriptor("CONFIG", "project", "project:target.fd")
            with self.assertRaisesRegex(prepare_sources.PrepareSourceError, "hash"):
                self.copy(root, source, prepare_model.ResourceIdentity("0" * 64, len(CONTENT)))
            observe = prepare_sources._source_observation
            calls = 0

            def changed(fd: int) -> tuple[int, ...]:
                nonlocal calls
                calls += 1
                result = observe(fd)
                return result if calls == 1 else result[:-1] + (result[-1] + 1,)

            with mock.patch.object(prepare_sources, "_source_observation", side_effect=changed), \
                    self.assertRaisesRegex(prepare_sources.PrepareSourceError, "changed"):
                self.copy(root, source, identity())

    def test_openat2_errno_classification_does_not_treat_resource_failure_as_unsafe(self) -> None:
        expected = {
            errno.ENOENT: "LOCAL_NOT_FOUND",
            errno.EACCES: "LOCAL_DENIED",
            errno.EPERM: "LOCAL_DENIED",
            errno.ELOOP: "LOCAL_UNSAFE",
            errno.EXDEV: "LOCAL_UNSAFE",
            errno.ENOTDIR: "LOCAL_UNSAFE",
            errno.ENXIO: "LOCAL_UNSAFE",
            errno.EMFILE: "READ_FAILED",
            errno.ENFILE: "READ_FAILED",
            errno.ENOMEM: "READ_FAILED",
            errno.EIO: "READ_FAILED",
            errno.EINTR: "READ_FAILED",
        }
        syscall = mock.Mock(return_value=-1)
        libc = mock.Mock(syscall=syscall)
        for number, reason in expected.items():
            with self.subTest(number=number), \
                    mock.patch.object(prepare_sources.ctypes, "CDLL", return_value=libc), \
                    mock.patch.object(prepare_sources.ctypes, "get_errno", return_value=number), \
                    self.assertRaises(prepare_sources.PrepareSourceError) as raised:
                prepare_sources._openat2(0, "candidate.fd", os.O_RDONLY, 0)
            self.assertEqual(raised.exception.reason, reason)

    def test_unix_socket_is_local_unsafe(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            path = root / "candidate.sock"
            listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                listener.bind(str(path))
                source = prepare_model.SourceDescriptor(
                    "CONFIG", "project", "project:candidate.sock",
                )
                with self.assertRaises(prepare_sources.PrepareSourceError) as raised:
                    self.copy(root, source, identity())
                self.assertEqual(raised.exception.reason, "LOCAL_UNSAFE")
            finally:
                listener.close()

    def test_staging_write_failure_is_a_publication_error(self) -> None:
        with mock.patch.object(
            prepare_sources.os, "write", side_effect=OSError(errno.ENOSPC, "injected"),
        ), self.assertRaises(prepare_store.PreparePublicationError):
            prepare_sources._write_all(123, CONTENT)


if __name__ == "__main__":
    unittest.main()
