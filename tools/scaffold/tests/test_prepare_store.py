from __future__ import annotations

import errno
import fcntl
import hashlib
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import prepare_store


CONTENT = b"exact prepared object"
IDENTITY = ("zero+resource:v1/file/v1?sha256=" + hashlib.sha256(CONTENT).hexdigest()
            + f"&size={len(CONTENT)}")


class PrepareStoreTests(unittest.TestCase):
    def store(self, root: Path) -> prepare_store.PrepareStore:
        return prepare_store.PrepareStore(root)

    def resource(self, root: Path) -> prepare_store.ResourceDirectory:
        return self.store(root).ensure_resource("ovmf", IDENTITY)

    def publish(self, resource: prepare_store.ResourceDirectory) -> None:
        with resource.lock(exclusive=True):
            resource.prepare_acquisition()
            descriptor, path = resource.create_staging()
            os.write(descriptor, CONTENT)
            readonly, _size, _digest = resource.verify_staging(descriptor, path)
            resource.publish_staging(readonly, path)

    def test_uses_independent_prepare_v1_namespace_without_prototype_state(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            old = root / "output/scaffold-workspace/prepare/state"
            old.mkdir(parents=True)
            os.chmod(root / "output", 0o700)
            os.chmod(root / "output/scaffold-workspace", 0o700)
            (old / "prototype").write_text("untouched")
            resource = self.resource(root)
            self.assertEqual(
                resource.root,
                root / "output/scaffold-workspace/prepare-v1/resources/ovmf",
            )
            self.assertTrue((root / "output/.scaffold-prepare-v1-init.lock").is_file())
            self.assertEqual((old / "prototype").read_text(), "untouched")
            self.assertFalse((resource.root / "state").exists())
            self.assertFalse((resource.root / "records").exists())
            self.assertFalse((resource.root / "quarantine").exists())

    def test_reuse_open_is_readonly_and_never_initializes_or_repairs(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            store = self.store(root)
            with self.assertRaises(prepare_store.PrepareStoreError):
                store.reuse_resource("ovmf", IDENTITY)
            self.assertFalse((root / "output").exists())

            resource = store.ensure_resource("ovmf", IDENTITY)
            resource.object_path.write_bytes(b"corrupt")
            os.chmod(resource.object_path, 0o600)
            reader = store.reuse_resource("ovmf", IDENTITY)
            with reader.lock(exclusive=False):
                self.assertFalse(reader.exact_object_available())
            self.assertEqual(resource.object_path.read_bytes(), b"corrupt")

    def test_ensure_cleans_stale_staging_and_replaces_corrupt_object(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            resource = self.resource(root)
            stale = resource.root / "staging" / ("a" * 64 + ".part")
            stale.write_bytes(b"stale")
            os.chmod(stale, 0o600)
            resource.object_path.write_bytes(b"corrupt")
            os.chmod(resource.object_path, 0o600)
            self.publish(resource)
            self.assertFalse(stale.exists())
            self.assertEqual(resource.object_path.read_bytes(), CONTENT)
            with resource.open_object() as descriptor:
                self.assertEqual(os.read(descriptor, len(CONTENT) + 1), CONTENT)

    def test_unknown_or_unsafe_staging_entry_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            resource = self.resource(root)
            unknown = resource.root / "staging/not-a-nonce"
            unknown.write_bytes(b"x")
            os.chmod(unknown, 0o600)
            with resource.lock(exclusive=True), self.assertRaises(
                prepare_store.PrepareStagingCleanupError,
            ):
                resource.prepare_acquisition()
            self.assertTrue(unknown.exists())

    def test_shared_and_exclusive_ofd_locks_cover_the_same_range(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            first = self.resource(root)
            second = self.store(root).reuse_resource("ovmf", IDENTITY)
            with first.lock(exclusive=False):
                with second.lock(exclusive=False, timeout_seconds=0.01):
                    pass
                with self.assertRaises(prepare_store.PrepareStoreUnavailable):
                    with second.lock(exclusive=True, timeout_seconds=0.01):
                        self.fail("writer entered")

    def test_atomic_publish_failure_does_not_authorize_object(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            resource = self.resource(Path(directory))
            with resource.lock(exclusive=True):
                resource.prepare_acquisition()
                descriptor, path = resource.create_staging()
                os.write(descriptor, CONTENT)
                descriptor, _size, _digest = resource.verify_staging(descriptor, path)
                with mock.patch.object(
                    prepare_store, "_rename_noreplace",
                    side_effect=prepare_store.PreparePublicationError("injected"),
                ), self.assertRaises(prepare_store.PreparePublicationError):
                    resource.publish_staging(descriptor, path)
            self.assertFalse(resource.object_path.exists())
            self.assertFalse(path.exists())

    def test_post_rename_readback_failure_retains_object_for_revalidation(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            resource = self.resource(Path(directory))
            with resource.lock(exclusive=True):
                resource.prepare_acquisition()
                descriptor, path = resource.create_staging()
                os.write(descriptor, CONTENT)
                descriptor, _size, _digest = resource.verify_staging(descriptor, path)
                verify = prepare_store._verify_exact_fd
                calls = 0

                def fail_after_rename(fd: int, identity: object) -> None:
                    nonlocal calls
                    calls += 1
                    if calls == 2:
                        raise prepare_store.PrepareStoreInvalid("injected readback failure")
                    verify(fd, identity)  # type: ignore[arg-type]

                with mock.patch.object(prepare_store, "_verify_exact_fd",
                                       side_effect=fail_after_rename), \
                        self.assertRaises(prepare_store.PreparePublicationError):
                    resource.publish_staging(descriptor, path)
            self.assertTrue(resource.object_path.is_file())
            self.assertFalse(path.exists())

    def test_staging_success_closes_writer_and_reopens_same_inode_readonly(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            resource = self.resource(Path(directory))
            with resource.lock(exclusive=True):
                resource.prepare_acquisition()
                writer, path = resource.create_staging()
                anchor = os.fstat(writer).st_dev, os.fstat(writer).st_ino
                os.write(writer, CONTENT)
                closed: list[int] = []
                real_close = os.close

                def close(fd: int) -> None:
                    if fd == writer:
                        closed.append(fd)
                    real_close(fd)

                with mock.patch("prepare_store.os.close", side_effect=close):
                    readonly, size, digest = resource.verify_staging(writer, path)
                self.assertIn(writer, closed)
                self.assertEqual(
                    (os.fstat(readonly).st_dev, os.fstat(readonly).st_ino), anchor,
                )
                self.assertEqual(fcntl.fcntl(readonly, fcntl.F_GETFL) & os.O_ACCMODE,
                                 os.O_RDONLY)
                self.assertEqual((size, digest), (len(CONTENT), hashlib.sha256(CONTENT).hexdigest()))
                resource.publish_staging(readonly, path)

    def test_publication_rejects_unverified_write_capable_staging_fd(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            resource = self.resource(Path(directory))
            with resource.lock(exclusive=True):
                resource.prepare_acquisition()
                writer, path = resource.create_staging()
                os.write(writer, CONTENT)
                with self.assertRaises(prepare_store.PreparePublicationError):
                    resource.publish_staging(writer, path)
                self.assertFalse(path.exists())
            self.assertFalse(resource.object_path.exists())

    def test_cleanup_attempts_close_unlink_and_fsync_and_removes_file(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            resource = self.resource(Path(directory))
            with resource.lock(exclusive=True):
                resource.prepare_acquisition()
                descriptor, path = resource.create_staging()
                events: list[str] = []
                real_close = os.close
                real_unlink = os.unlink
                real_fsync = os.fsync

                def close(fd: int) -> None:
                    if fd == descriptor:
                        events.append("close")
                        raise OSError(errno.EIO, "injected close failure")
                    real_close(fd)

                def unlink(name: str, *, dir_fd: int) -> None:
                    if name == path.name:
                        events.append("unlink")
                    real_unlink(name, dir_fd=dir_fd)

                def fsync(fd: int) -> None:
                    if os.fstat(fd).st_mode & 0o170000 == 0o040000:
                        events.append("fsync")
                    real_fsync(fd)

                try:
                    with mock.patch("prepare_store.os.close", side_effect=close), \
                            mock.patch("prepare_store.os.unlink", side_effect=unlink), \
                            mock.patch("prepare_store.os.fsync", side_effect=fsync), \
                            self.assertRaises(prepare_store.PrepareStagingCleanupError):
                        resource.discard_staging(descriptor, path)
                finally:
                    real_close(descriptor)
                self.assertEqual(events[:3], ["close", "unlink", "fsync"])
                self.assertFalse(path.exists())

    def test_repository_and_locked_subdirectory_replacement_fail_closed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            root = parent / "repo"
            root.mkdir(mode=0o700)
            resource = self.resource(root)
            with resource.lock(exclusive=True):
                lock_path = resource.lock_path
                displaced_lock = lock_path.with_name("resource.lock.old")
                lock_path.rename(displaced_lock)
                replacement = os.open(
                    lock_path, os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC, 0o600,
                )
                os.close(replacement)
                with self.assertRaisesRegex(prepare_store.PrepareStoreInvalid,
                                            "lock pathname changed"):
                    resource.create_staging()
                lock_path.unlink()
                displaced_lock.rename(lock_path)

                staging = resource.root / "staging"
                displaced = resource.root / "staging.old"
                staging.rename(displaced)
                staging.mkdir(mode=0o700)
                with self.assertRaisesRegex(prepare_store.PrepareStoreInvalid, "inode changed"):
                    resource.create_staging()
                staging.rmdir()
                displaced.rename(staging)

            displaced_root = parent / "repo.old"
            root.rename(displaced_root)
            root.mkdir(mode=0o700)
            with self.assertRaisesRegex(prepare_store.PrepareStoreInvalid, "project root inode"):
                with resource.lock(exclusive=False):
                    self.fail("replacement repository acquired the old resource authority")

    def test_concurrent_mkdir_eexist_reopens_and_fully_validates(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            parent_path = Path(directory)
            parent = os.open(parent_path, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
            real_mkdir = os.mkdir
            synced: list[tuple[int, int]] = []

            def raced_mkdir(name: str, mode: int, *, dir_fd: int) -> None:
                real_mkdir(name, mode, dir_fd=dir_fd)
                raise FileExistsError

            def fsync(descriptor: int) -> None:
                metadata = os.fstat(descriptor)
                synced.append((metadata.st_dev, metadata.st_ino))

            try:
                with mock.patch("prepare_store.os.mkdir", side_effect=raced_mkdir), \
                        mock.patch("prepare_store.os.fsync", side_effect=fsync):
                    descriptor = prepare_store._open_or_create_dir(
                        parent, "raced", managed=True,
                    )
                self.assertEqual(os.stat("raced", dir_fd=parent).st_ino,
                                 os.fstat(descriptor).st_ino)
                self.assertEqual(
                    set(synced),
                    {(os.fstat(parent).st_dev, os.fstat(parent).st_ino),
                     (os.fstat(descriptor).st_dev, os.fstat(descriptor).st_ino)},
                )
                os.close(descriptor)
            finally:
                os.close(parent)

    def test_anchored_opens_classify_symlinks_without_changing_absent_ok(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            parent = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
            (root / "target").mkdir()
            (root / "dir-link").symlink_to("target")
            (root / "file-target").write_bytes(b"x")
            os.chmod(root / "file-target", 0o600)
            (root / "file-link").symlink_to("file-target")
            try:
                with self.assertRaises(prepare_store.PrepareStoreInvalid):
                    prepare_store._open_dir_at(parent, "dir-link", managed=False)
                with self.assertRaises(prepare_store.PrepareStoreInvalid):
                    prepare_store._open_regular_at(
                        parent, "file-link", os.O_RDONLY, "test object",
                    )
                with self.assertRaises(FileNotFoundError):
                    prepare_store._open_regular_at(
                        parent, "absent", os.O_RDONLY, "test object", absent_ok=True,
                    )
            finally:
                os.close(parent)


if __name__ == "__main__":
    unittest.main()
