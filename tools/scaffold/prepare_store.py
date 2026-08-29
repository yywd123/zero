from __future__ import annotations

import contextlib
import ctypes
import errno
import fcntl
import hashlib
import os
import re
import secrets
import stat
import struct
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterator, NoReturn

import prepare_model


LOCK_TIMEOUT_SECONDS = 10.0
_DIRECTORY_MODE = 0o700
_FILE_MODE = 0o600
_FLOCK_FORMAT = "hhqqi"
_RENAME_NOREPLACE = 1
_STAGING_NAME = re.compile(r"[0-9a-f]{64}\.part")


class PrepareStoreError(RuntimeError):
    pass


class PrepareStoreUnavailable(PrepareStoreError):
    pass


class PrepareStoreInvalid(PrepareStoreError):
    pass


class PreparePublicationError(PrepareStoreError):
    pass


class PrepareStoreInitError(PrepareStoreError):
    pass


class PrepareStagingCleanupError(PrepareStoreError):
    pass


class PrepareStagingVerificationError(PrepareStoreError):
    def __init__(
        self, message: str, *, observed_size: int | None = None,
        observed_sha256: str | None = None,
    ) -> None:
        super().__init__(message)
        self.observed_size = observed_size
        self.observed_sha256 = observed_sha256


class PrepareUnlockError(PrepareStoreError):
    pass


class PrepareLockUnavailable(PrepareStoreUnavailable):
    pass


class PrepareObjectInvalid(PrepareStoreInvalid):
    pass


@dataclass(frozen=True)
class ResourceDirectory:
    project_root: Path
    root: Path
    name: str
    identity: prepare_model.ResourceIdentity
    repository_anchor: tuple[int, int]
    directory_anchors: tuple[tuple[str, tuple[int, int]], ...]
    _lock_state: threading.local = field(
        default_factory=threading.local, compare=False, repr=False,
    )

    @property
    def lock_path(self) -> Path:
        return self.root / "lock" / "resource.lock"

    @property
    def staging_path(self) -> Path:
        active = getattr(self._lock_state, "staging_path", None)
        return active if isinstance(active, Path) else self.root / "staging"

    @property
    def object_path(self) -> Path:
        return self.root / "objects" / "sha256" / self.identity.sha256

    @contextlib.contextmanager
    def lock(
        self, *, exclusive: bool, timeout_seconds: float = LOCK_TIMEOUT_SECONDS,
    ) -> Iterator[None]:
        if getattr(self._lock_state, "active", False):
            raise PrepareStoreError("resource locks are not recursive")
        try:
            lock_dir = _open_resource_subdir(self, "lock")
        except PrepareStoreUnavailable as error:
            raise PrepareLockUnavailable("resource lock is unavailable") from error
        try:
            try:
                descriptor = _open_regular_at(
                    lock_dir, "resource.lock", os.O_RDWR, "resource lock",
                )
            except (PrepareStoreUnavailable, PrepareStoreInvalid, OSError) as error:
                raise PrepareLockUnavailable("resource lock is unavailable") from error
        finally:
            os.close(lock_dir)
        try:
            try:
                _acquire_lock(
                    descriptor, fcntl.F_WRLCK if exclusive else fcntl.F_RDLCK,
                    timeout_seconds, self.name,
                )
            except PrepareStoreUnavailable as error:
                raise PrepareLockUnavailable("resource lock is unavailable") from error
            self._lock_state.active = True
            self._lock_state.exclusive = exclusive
            metadata = os.fstat(descriptor)
            self._lock_state.lock_anchor = (metadata.st_dev, metadata.st_ino)
            try:
                yield
            finally:
                self._lock_state.active = False
                self._lock_state.exclusive = False
                self._lock_state.lock_anchor = None
                self._lock_state.staging_path = None
                self._lock_state.verified_staging = {}
                try:
                    _unlock(descriptor)
                except PrepareStoreError as error:
                    raise PrepareUnlockError("resource lock release failed") from error
        finally:
            os.close(descriptor)

    def exact_object_available(self) -> bool:
        self._require_lock()
        try:
            descriptor = self.open_object_locked()
        except FileNotFoundError:
            return False
        except PrepareStoreError:
            return False
        else:
            os.close(descriptor)
            return True

    def open_object_locked(self) -> int:
        self._require_lock()
        objects = _open_resource_subdir(self, "objects", "sha256")
        try:
            descriptor = _open_regular_at(
                objects, self.identity.sha256, os.O_RDONLY, "CAS object",
                absent_ok=True,
            )
        finally:
            os.close(objects)
        try:
            _verify_exact_fd(descriptor, self.identity)
        except PrepareStoreInvalid as error:
            os.close(descriptor)
            raise PrepareObjectInvalid("CAS object is invalid") from error
        return descriptor

    @contextlib.contextmanager
    def open_object(
        self, *, timeout_seconds: float = LOCK_TIMEOUT_SECONDS,
    ) -> Iterator[int]:
        with self.lock(exclusive=False, timeout_seconds=timeout_seconds):
            descriptor = self.open_object_locked()
            try:
                yield descriptor
            finally:
                os.close(descriptor)

    def prepare_acquisition(self) -> None:
        """Remove invalid CAS and stale canonical staging under the writer lock."""
        self._require_exclusive_lock()
        objects = _open_resource_subdir(self, "objects", "sha256")
        try:
            try:
                descriptor = _open_regular_at(
                    objects, self.identity.sha256, os.O_RDONLY, "CAS object",
                    absent_ok=True,
                )
            except FileNotFoundError:
                pass
            except PrepareStoreError:
                _unlink_safe_at(objects, self.identity.sha256, "invalid CAS object")
                os.fsync(objects)
            else:
                try:
                    _verify_exact_fd(descriptor, self.identity)
                except PrepareStoreError:
                    os.close(descriptor)
                    _unlink_safe_at(objects, self.identity.sha256, "invalid CAS object")
                    os.fsync(objects)
                else:
                    os.close(descriptor)
        finally:
            os.close(objects)

        staging = _open_resource_subdir(self, "staging")
        try:
            try:
                changed = False
                for name in os.listdir(staging):
                    if _STAGING_NAME.fullmatch(name) is None:
                        raise PrepareStoreInvalid(f"unknown staging entry: {name}")
                    _unlink_safe_at(staging, name, "stale staging file")
                    changed = True
                if changed:
                    os.fsync(staging)
            except BaseException as error:
                raise PrepareStagingCleanupError("stale staging cleanup failed") from error
        finally:
            os.close(staging)

    def create_staging(self) -> tuple[int, Path]:
        self._require_exclusive_lock()
        name = secrets.token_hex(32) + ".part"
        staging = _open_resource_subdir(self, "staging")
        try:
            descriptor = os.open(
                name, os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW,
                _FILE_MODE, dir_fd=staging,
            )
            try:
                _validate_file_fd(descriptor, _FILE_MODE, "staging file")
                os.fsync(staging)
            except BaseException:
                try:
                    os.close(descriptor)
                    _unlink_safe_at(staging, name, "staging file")
                    os.fsync(staging)
                except BaseException as cleanup_error:
                    raise PrepareStagingCleanupError(
                        "failed staging creation cleanup failed",
                    ) from cleanup_error
                raise
        finally:
            os.close(staging)
        path = self.root / "staging" / name
        self._lock_state.staging_path = path
        return descriptor, path

    def verify_staging(self, descriptor: int, path: Path) -> tuple[int, int, str]:
        """Close the staging writer, then verify the same inode through an anchored RO fd."""
        self._require_exclusive_lock()
        _require_child(path, self.root / "staging")
        writer_anchor: tuple[int, int] | None = None
        close_error: BaseException | None = None
        try:
            metadata = os.fstat(descriptor)
            flags = fcntl.fcntl(descriptor, fcntl.F_GETFL)
            if flags & os.O_ACCMODE == os.O_RDONLY:
                raise PrepareStagingVerificationError("staging writer is not write-capable")
            writer_anchor = (metadata.st_dev, metadata.st_ino)
            os.fsync(descriptor)
        except BaseException as error:
            close_error = error
        try:
            os.close(descriptor)
        except OSError as error:
            if error.errno != errno.EBADF and close_error is None:
                close_error = error
        if close_error is not None:
            if isinstance(close_error, PrepareStagingVerificationError):
                raise close_error
            raise PrepareStagingVerificationError("staging writer close or fsync failed") \
                from close_error
        assert writer_anchor is not None

        staging = _open_resource_subdir(self, "staging")
        try:
            readonly = _open_regular_at(
                staging, path.name, os.O_RDONLY, "staging readback",
            )
        finally:
            os.close(staging)
        try:
            flags = fcntl.fcntl(readonly, fcntl.F_GETFL)
            metadata = os.fstat(readonly)
            if flags & os.O_ACCMODE != os.O_RDONLY \
                    or (metadata.st_dev, metadata.st_ino) != writer_anchor:
                raise PrepareStagingVerificationError(
                    "staging readback is not the closed writer inode",
                )
            size, digest = _observe_fd(readonly)
            if size != self.identity.size or digest != self.identity.sha256:
                raise PrepareStagingVerificationError(
                    "staging does not match ResourceIdentity",
                    observed_size=min(size, self.identity.size + 1),
                    observed_sha256=digest if size == self.identity.size else None,
                )
            verified = getattr(self._lock_state, "verified_staging", None)
            if not isinstance(verified, dict):
                verified = {}
                self._lock_state.verified_staging = verified
            verified[readonly] = (metadata.st_dev, metadata.st_ino, path.name)
            return readonly, size, digest
        except BaseException:
            os.close(readonly)
            raise

    def discard_staging(self, descriptor: int | None, path: Path) -> None:
        self._require_exclusive_lock()
        _require_child(path, self.root / "staging")
        failures: list[BaseException] = []
        verified = getattr(self._lock_state, "verified_staging", None)
        if isinstance(verified, dict) and descriptor is not None:
            verified.pop(descriptor, None)
        if descriptor is not None:
            try:
                os.close(descriptor)
            except OSError as error:
                if error.errno != errno.EBADF:
                    failures.append(error)

        staging: int | None = None
        try:
            staging = _open_resource_subdir(self, "staging")
        except BaseException as error:
            failures.append(error)
        if staging is not None:
            try:
                try:
                    _unlink_safe_at(staging, path.name, "staging file")
                except FileNotFoundError:
                    pass
                except BaseException as error:
                    failures.append(error)
                try:
                    os.fsync(staging)
                except BaseException as error:
                    failures.append(error)

                try:
                    os.stat(path.name, dir_fd=staging, follow_symlinks=False)
                except FileNotFoundError:
                    pass
                except BaseException as error:
                    failures.append(error)
                else:
                    # A transient cleanup failure must not leave a safely removable file.
                    try:
                        _unlink_safe_at(staging, path.name, "staging file")
                        os.fsync(staging)
                    except BaseException as error:
                        failures.append(error)
                    try:
                        os.stat(path.name, dir_fd=staging, follow_symlinks=False)
                    except FileNotFoundError:
                        pass
                    except BaseException as error:
                        failures.append(error)
                    else:
                        failures.append(PrepareStagingCleanupError(
                            "staging file remains after cleanup",
                        ))
            finally:
                os.close(staging)
        if failures:
            raise PrepareStagingCleanupError("staging cleanup failed") from failures[0]

    def publish_staging(self, descriptor: int, path: Path) -> Path:
        self._require_exclusive_lock()
        _require_child(path, self.root / "staging")
        renamed = False
        descriptor_open = True
        try:
            verified = getattr(self._lock_state, "verified_staging", None)
            token = verified.pop(descriptor, None) if isinstance(verified, dict) else None
            flags = fcntl.fcntl(descriptor, fcntl.F_GETFL)
            metadata = os.fstat(descriptor)
            if token != (metadata.st_dev, metadata.st_ino, path.name) \
                    or flags & os.O_ACCMODE != os.O_RDONLY:
                raise PreparePublicationError(
                    "publication requires a verified read-only staging descriptor",
                )
            _verify_exact_fd(descriptor, self.identity)
            staging = _open_resource_subdir(self, "staging")
            try:
                pathname = os.stat(path.name, dir_fd=staging, follow_symlinks=False)
                if (pathname.st_dev, pathname.st_ino) != (metadata.st_dev, metadata.st_ino):
                    raise PreparePublicationError("verified staging pathname changed")
                objects = _open_resource_subdir(self, "objects", "sha256")
                try:
                    _rename_noreplace(staging, path.name, objects, self.identity.sha256)
                    renamed = True
                    os.fsync(staging)
                    os.fsync(objects)
                finally:
                    os.close(objects)
            finally:
                os.close(staging)
            os.close(descriptor)
            descriptor_open = False
            objects = _open_resource_subdir(self, "objects", "sha256")
            try:
                descriptor = _open_regular_at(
                    objects, self.identity.sha256, os.O_RDONLY, "published CAS object",
                )
                try:
                    _verify_exact_fd(descriptor, self.identity)
                finally:
                    os.close(descriptor)
            finally:
                os.close(objects)
        except BaseException as error:
            if not renamed:
                try:
                    self.discard_staging(descriptor if descriptor_open else None, path)
                    descriptor_open = False
                except BaseException as cleanup_error:
                    raise PrepareStagingCleanupError(
                        "staging cleanup after publication failure failed",
                    ) from cleanup_error
            if isinstance(error, PrepareStagingCleanupError):
                raise
            raise PreparePublicationError(
                "CAS publication or readback failed" if renamed
                else "CAS publication failed before commit",
            ) from error
        finally:
            if descriptor_open:
                try:
                    os.close(descriptor)
                except OSError:
                    pass
        return self.object_path

    def _require_lock(self) -> None:
        if not getattr(self._lock_state, "active", False):
            raise PrepareStoreError("managed resource access requires the resource lock")

    def _require_exclusive_lock(self) -> None:
        if not getattr(self._lock_state, "active", False) \
                or not getattr(self._lock_state, "exclusive", False):
            raise PrepareStoreError("managed resource write requires the exclusive lock")


class PrepareStore:
    def __init__(self, project_root: Path) -> None:
        self.project_root = Path(project_root)
        try:
            descriptor = _open_project_root(self.project_root)
        except PrepareStoreInvalid:
            raise
        except PrepareStoreError as error:
            raise PrepareStoreInitError("Prepare store root is unavailable") from error
        try:
            metadata = os.fstat(descriptor)
            self.repository_anchor = (metadata.st_dev, metadata.st_ino)
        finally:
            os.close(descriptor)
        self.output = self.project_root / "output"
        self.root = self.output / "scaffold-workspace" / "prepare-v1"
        self.init_lock_path = self.output / ".scaffold-prepare-v1-init.lock"

    def ensure_resource(self, name: str, identity: str) -> ResourceDirectory:
        canonical_name, parsed = _parse_resource(name, identity)
        project = _open_project_root(self.project_root, self.repository_anchor)
        try:
            output = _open_or_create_dir(project, "output", managed=False)
            try:
                init_fd = _open_or_create_lock(output, ".scaffold-prepare-v1-init.lock",
                                               "prepare-v1 init lock")
                _acquire_lock(init_fd, fcntl.F_WRLCK, LOCK_TIMEOUT_SECONDS, "init")
                try:
                    workspace = _open_or_create_dir(output, "scaffold-workspace", managed=False)
                    try:
                        prepare = _open_or_create_dir(workspace, "prepare-v1", managed=True)
                        try:
                            resources = _open_or_create_dir(prepare, "resources", managed=True)
                            try:
                                resource = _open_or_create_dir(resources, canonical_name, managed=True)
                                try:
                                    for component in ("lock", "staging", "objects"):
                                        child = _open_or_create_dir(resource, component, managed=True)
                                        os.close(child)
                                    objects = _open_dir_at(resource, "objects", managed=True)
                                    try:
                                        sha = _open_or_create_dir(objects, "sha256", managed=True)
                                        os.close(sha)
                                    finally:
                                        os.close(objects)
                                    lock_dir = _open_dir_at(resource, "lock", managed=True)
                                    try:
                                        lock_fd = _open_or_create_lock(
                                            lock_dir, "resource.lock", "resource lock",
                                        )
                                        os.close(lock_fd)
                                    finally:
                                        os.close(lock_dir)
                                finally:
                                    os.close(resource)
                            finally:
                                os.close(resources)
                        finally:
                            os.close(prepare)
                    finally:
                        os.close(workspace)
                finally:
                    _unlock(init_fd)
                    os.close(init_fd)
            finally:
                os.close(output)
        except PrepareStoreInvalid:
            raise
        except PrepareStoreError as error:
            raise PrepareStoreInitError("Prepare store initialization failed") from error
        except OSError as error:
            raise PrepareStoreInitError("Prepare store initialization failed") from error
        finally:
            os.close(project)
        try:
            return self._resource(canonical_name, parsed)
        except PrepareStoreUnavailable as error:
            raise PrepareStoreInvalid(
                "managed resource disappeared after initialization",
            ) from error

    def reuse_resource(self, name: str, identity: str) -> ResourceDirectory:
        canonical_name, parsed = _parse_resource(name, identity)
        resource = self._resource(canonical_name, parsed)
        descriptor = _open_resource_subdir(resource, "lock")
        os.close(descriptor)
        return resource

    def _resource(
        self, name: str, identity: prepare_model.ResourceIdentity,
    ) -> ResourceDirectory:
        return ResourceDirectory(
            project_root=self.project_root,
            root=self.root / "resources" / name,
            name=name,
            identity=identity,
            repository_anchor=self.repository_anchor,
            directory_anchors=_capture_resource_anchors(
                self.project_root, self.repository_anchor, name,
            ),
        )


def _parse_resource(name: str, identity: str) -> tuple[str, prepare_model.ResourceIdentity]:
    try:
        canonical = prepare_model.canonical_resource_name(name)
        parsed = prepare_model.parse_resource_identity(identity)
    except prepare_model.PrepareModelError as error:
        raise PrepareStoreError("resource key is invalid") from error
    return canonical, parsed


def _open_project_root(path: Path, anchor: tuple[int, int] | None = None) -> int:
    try:
        descriptor = os.open(
            path, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
        )
    except OSError as error:
        if error.errno in {errno.ELOOP, errno.ENOTDIR}:
            raise PrepareStoreInvalid("project root pathname is unsafe") from error
        raise PrepareStoreUnavailable("project root is unavailable") from error
    metadata = os.fstat(descriptor)
    if metadata.st_uid != os.geteuid() or metadata.st_mode & 0o022:
        os.close(descriptor)
        raise PrepareStoreInvalid("project root has unsafe owner or mode")
    if anchor is not None and (metadata.st_dev, metadata.st_ino) != anchor:
        os.close(descriptor)
        raise PrepareStoreInvalid("project root inode changed")
    return descriptor


def _open_resource_subdir(resource: ResourceDirectory, *parts: str) -> int:
    descriptor = _open_project_root(resource.project_root, resource.repository_anchor)
    try:
        anchors = dict(resource.directory_anchors)
        prefix: list[str] = []
        for component in ("output", "scaffold-workspace", "prepare-v1", "resources",
                          resource.name, *parts):
            next_descriptor = _open_dir_at(
                descriptor, component,
                managed=component not in {"output", "scaffold-workspace"},
            )
            os.close(descriptor)
            descriptor = next_descriptor
            prefix.append(component)
            metadata = os.fstat(descriptor)
            key = "/".join(prefix)
            if anchors.get(key) != (metadata.st_dev, metadata.st_ino):
                raise PrepareStoreInvalid(f"managed directory inode changed: {component}")
            if component == resource.name and getattr(resource._lock_state, "active", False):
                lock_dir = _open_dir_at(descriptor, "lock", managed=True)
                try:
                    lock_metadata = os.fstat(lock_dir)
                    lock_key = key + "/lock"
                    if anchors.get(lock_key) != (lock_metadata.st_dev, lock_metadata.st_ino):
                        raise PrepareStoreInvalid("managed lock directory inode changed")
                    lock_fd = _open_regular_at(
                        lock_dir, "resource.lock", os.O_RDWR, "resource lock",
                    )
                    try:
                        held_anchor = getattr(resource._lock_state, "lock_anchor", None)
                        current = os.fstat(lock_fd)
                        if held_anchor != (current.st_dev, current.st_ino):
                            raise PrepareStoreInvalid("resource lock pathname changed while held")
                    finally:
                        os.close(lock_fd)
                finally:
                    os.close(lock_dir)
        return descriptor
    except BaseException:
        os.close(descriptor)
        raise


def _capture_resource_anchors(
    project_root: Path, repository_anchor: tuple[int, int], resource_name: str,
) -> tuple[tuple[str, tuple[int, int]], ...]:
    descriptor = _open_project_root(project_root, repository_anchor)
    anchors: list[tuple[str, tuple[int, int]]] = []
    prefix: list[str] = []
    try:
        components = (
            "output", "scaffold-workspace", "prepare-v1", "resources", resource_name,
            "lock", "staging", "objects", "sha256",
        )
        for component in components:
            next_descriptor = _open_dir_at(
                descriptor, component,
                managed=component not in {"output", "scaffold-workspace"},
            )
            os.close(descriptor)
            descriptor = next_descriptor
            prefix.append(component)
            metadata = os.fstat(descriptor)
            anchors.append(("/".join(prefix), (metadata.st_dev, metadata.st_ino)))
            if component in {"lock", "staging"}:
                os.close(descriptor)
                descriptor = _open_project_root(project_root, repository_anchor)
                prefix = []
                for ancestor in ("output", "scaffold-workspace", "prepare-v1", "resources",
                                 resource_name):
                    next_descriptor = _open_dir_at(
                        descriptor, ancestor,
                        managed=ancestor not in {"output", "scaffold-workspace"},
                    )
                    os.close(descriptor)
                    descriptor = next_descriptor
                    prefix.append(ancestor)
        return tuple(dict(anchors).items())
    finally:
        os.close(descriptor)


def _open_dir_at(parent: int, name: str, *, managed: bool) -> int:
    try:
        descriptor = os.open(
            name, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
            dir_fd=parent,
        )
    except FileNotFoundError as error:
        raise PrepareStoreUnavailable(f"managed directory is absent: {name}") from error
    except OSError as error:
        _raise_anchored_open_error(error, f"managed directory pathname is unsafe: {name}",
                                   f"managed directory is unavailable: {name}")
    try:
        metadata = os.fstat(descriptor)
        parent_metadata = os.fstat(parent)
    except OSError as error:
        os.close(descriptor)
        raise PrepareStoreUnavailable(f"managed directory is unavailable: {name}") from error
    expected_mode = _DIRECTORY_MODE if managed else None
    if metadata.st_uid != os.geteuid() or metadata.st_dev != parent_metadata.st_dev \
            or metadata.st_mode & 0o022 \
            or (expected_mode is not None and stat.S_IMODE(metadata.st_mode) != expected_mode):
        os.close(descriptor)
        raise PrepareStoreInvalid(f"managed directory is unsafe: {name}")
    return descriptor


def _open_or_create_dir(parent: int, name: str, *, managed: bool) -> int:
    try:
        return _open_dir_at(parent, name, managed=managed)
    except PrepareStoreUnavailable:
        try:
            os.mkdir(name, _DIRECTORY_MODE, dir_fd=parent)
        except FileExistsError:
            pass
        descriptor = _open_dir_at(parent, name, managed=managed)
        os.fsync(descriptor)
        os.fsync(parent)
        metadata = os.fstat(descriptor)
        pathname = os.stat(name, dir_fd=parent, follow_symlinks=False)
        if (metadata.st_dev, metadata.st_ino) != (pathname.st_dev, pathname.st_ino):
            os.close(descriptor)
            raise PrepareStoreInvalid(f"managed directory changed after creation: {name}")
        return descriptor


def _open_or_create_lock(parent: int, name: str, label: str) -> int:
    created = False
    try:
        descriptor = os.open(
            name, os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW,
            _FILE_MODE, dir_fd=parent,
        )
        created = True
    except FileExistsError:
        descriptor = _open_regular_at(parent, name, os.O_RDWR, label)
    try:
        _validate_file_fd(descriptor, _FILE_MODE, label)
        metadata = os.fstat(descriptor)
        pathname = os.stat(name, dir_fd=parent, follow_symlinks=False)
    except BaseException:
        os.close(descriptor)
        raise
    if metadata.st_nlink != 1 or (metadata.st_dev, metadata.st_ino) != \
            (pathname.st_dev, pathname.st_ino):
        os.close(descriptor)
        raise PrepareStoreInvalid(f"{label} inode is unsafe")
    if created:
        os.fsync(descriptor)
        os.fsync(parent)
    return descriptor


def _open_regular_at(
    parent: int, name: str, flags: int, label: str, *, absent_ok: bool = False,
) -> int:
    try:
        descriptor = os.open(name, flags | os.O_CLOEXEC | os.O_NOFOLLOW, dir_fd=parent)
    except FileNotFoundError:
        if absent_ok:
            raise
        raise PrepareStoreUnavailable(f"{label} is absent")
    except OSError as error:
        _raise_anchored_open_error(error, f"{label} pathname is unsafe",
                                   f"{label} is unavailable")
    try:
        _validate_file_fd(descriptor, _FILE_MODE, label)
        metadata = os.fstat(descriptor)
        pathname = os.stat(name, dir_fd=parent, follow_symlinks=False)
    except OSError as error:
        os.close(descriptor)
        if error.errno in {errno.ENOENT, errno.ELOOP, errno.ENOTDIR, errno.EXDEV}:
            raise PrepareStoreInvalid(f"{label} pathname changed or is unsafe") from error
        raise PrepareStoreUnavailable(f"{label} is unavailable") from error
    except BaseException:
        os.close(descriptor)
        raise
    if metadata.st_nlink != 1 or (metadata.st_dev, metadata.st_ino) != \
            (pathname.st_dev, pathname.st_ino):
        os.close(descriptor)
        raise PrepareStoreInvalid(f"{label} inode changed")
    return descriptor


def _raise_anchored_open_error(
    error: OSError, invalid_message: str, unavailable_message: str,
) -> NoReturn:
    if error.errno in {errno.ELOOP, errno.ENOTDIR, errno.EXDEV}:
        raise PrepareStoreInvalid(invalid_message) from error
    raise PrepareStoreUnavailable(unavailable_message) from error


def _validate_file_fd(descriptor: int, mode: int, label: str) -> None:
    metadata = os.fstat(descriptor)
    if not stat.S_ISREG(metadata.st_mode) or metadata.st_uid != os.geteuid() \
            or stat.S_IMODE(metadata.st_mode) != mode \
            or not fcntl.fcntl(descriptor, fcntl.F_GETFD) & fcntl.FD_CLOEXEC:
        raise PrepareStoreInvalid(f"{label} has unsafe owner, mode, type, or flags")


def _verify_exact_fd(descriptor: int, identity: prepare_model.ResourceIdentity) -> None:
    size, digest = _observe_fd(descriptor)
    if size != identity.size or digest != identity.sha256:
        raise PrepareStoreInvalid("managed object does not match ResourceIdentity")


def _observe_fd(descriptor: int) -> tuple[int, str]:
    before = os.fstat(descriptor)
    digest = hashlib.sha256()
    size = 0
    os.lseek(descriptor, 0, os.SEEK_SET)
    while True:
        chunk = os.read(descriptor, 1024 * 1024)
        if not chunk:
            break
        size += len(chunk)
        digest.update(chunk)
    after = os.fstat(descriptor)
    if (before.st_dev, before.st_ino, before.st_size, before.st_mtime_ns,
            before.st_ctime_ns) != (after.st_dev, after.st_ino, after.st_size,
                                    after.st_mtime_ns, after.st_ctime_ns):
        raise PrepareStoreInvalid("managed object changed during verification")
    os.lseek(descriptor, 0, os.SEEK_SET)
    return size, digest.hexdigest()


def _unlink_safe_at(parent: int, name: str, label: str) -> None:
    metadata = os.stat(name, dir_fd=parent, follow_symlinks=False)
    if not stat.S_ISREG(metadata.st_mode) or metadata.st_uid != os.geteuid() \
            or stat.S_IMODE(metadata.st_mode) != _FILE_MODE or metadata.st_nlink != 1:
        raise PrepareStoreInvalid(f"{label} is unsafe")
    os.unlink(name, dir_fd=parent)


def _require_child(path: Path, parent: Path) -> None:
    if path.parent != parent or _STAGING_NAME.fullmatch(path.name) is None:
        raise PrepareStoreInvalid("staging path is not canonical")


def _rename_noreplace(source_dir: int, source: str, target_dir: int, target: str) -> None:
    libc = ctypes.CDLL(None, use_errno=True)
    renameat2 = getattr(libc, "renameat2", None)
    if renameat2 is None:
        raise PreparePublicationError("renameat2 is unavailable")
    result = renameat2(source_dir, os.fsencode(source), target_dir, os.fsencode(target),
                       _RENAME_NOREPLACE)
    if result != 0:
        number = ctypes.get_errno()
        if number == errno.EEXIST:
            raise FileExistsError(number, os.strerror(number), target)
        raise PreparePublicationError(f"renameat2 failed: {os.strerror(number)}")


def _acquire_lock(descriptor: int, operation: int, timeout: float, name: str) -> None:
    if not isinstance(timeout, (int, float)) or isinstance(timeout, bool) or timeout < 0:
        raise PrepareStoreError("lock timeout is invalid")
    request = struct.pack(_FLOCK_FORMAT, operation, os.SEEK_SET, 0, 0, 0)
    deadline = time.monotonic() + timeout
    while True:
        try:
            fcntl.fcntl(descriptor, fcntl.F_OFD_SETLK, request)
            return
        except OSError as error:
            if error.errno not in {errno.EACCES, errno.EAGAIN}:
                raise PrepareStoreError(f"resource lock failed: {name}") from error
            if time.monotonic() >= deadline:
                raise PrepareStoreUnavailable(f"resource lock timed out: {name}") from error
            time.sleep(min(0.05, max(0.0, deadline - time.monotonic())))


def _unlock(descriptor: int) -> None:
    request = struct.pack(_FLOCK_FORMAT, fcntl.F_UNLCK, os.SEEK_SET, 0, 0, 0)
    try:
        fcntl.fcntl(descriptor, fcntl.F_OFD_SETLK, request)
    except OSError as error:
        raise PrepareStoreError("resource lock release failed") from error
