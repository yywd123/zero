from __future__ import annotations

import contextlib
import fcntl
import hashlib
import json
import os
import re
import shutil
import stat
import struct
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator

import common
import kernel_closure


LOCK_TIMEOUT_SECONDS = 10.0
_FLOCK_FORMAT = "hhqqi"
_PATH_SEGMENT = re.compile(r"[A-Za-z0-9_.-]+")


class BuildOutputError(RuntimeError):
    pass


@dataclass(frozen=True)
class BuildOutputNamespace:
    identity: str
    object_dir: Path
    relative_object_dir: str
    record: dict[str, object]

    @property
    def lock_path(self) -> Path:
        return (
            common.REPO_ROOT / "output" / "scaffold-workspace" / "build"
            / "locks" / f"{common.value_identity(self.relative_object_dir)}.lock"
        )


def resolve_namespace(make_variables: dict[str, str], toolchain: str) -> BuildOutputNamespace:
    mode = make_variables["BUILD_MODE"]
    architecture = make_variables["ARCH"]
    if toolchain not in {"gcc", "clang"}:
        raise BuildOutputError(f"unsupported build toolchain: {toolchain}")
    suffix = f"{architecture}-{toolchain}"
    if make_variables["QEMU_INTEGRATION_TEST"] == "1":
        suffix += "-qemu-integration"
        if make_variables["VTD_DENY_ALL_ACTIVATION"] == "1":
            suffix += "-vtd-deny-all"
        external = False
    else:
        external_value = make_variables.get("EXTERNAL_ROOT")
        if external_value is None:
            external = (make_variables["VTD_DENY_ALL_ACTIVATION"] == "1"
                        and make_variables["QEMU_INTEGRATION_TEST"] != "1")
        elif external_value in ("0", "1"):
            external = external_value == "1"
        else:
            raise BuildOutputError("EXTERNAL_ROOT must be 0 or 1")
        terminal_profile = make_variables['ROOT_IMAGE_PROFILE'] if not external else "generic"
        suffix += f"-production-{terminal_profile}"
        if not external and make_variables["ROOT_FIXTURE_EXIT_AFTER_READY"] == "1":
            suffix += "-acceptance-completion"
        smoke = int(make_variables["PRODUCTION_SMOKE_INJECT_MASK"])
        if external:
            smoke &= 3
        if smoke:
            suffix += f"-smoke-i{smoke}"
        if make_variables["VTD_DENY_ALL_ACTIVATION"] == "1":
            suffix += "-vtd-deny-all"
        elif external:
            suffix += "-external-root"
        # root 映像槽换成模板 occupant 时必须换目录，否则会覆盖同 variant 的
        # production 产物（zero.efi / root.bnd 是同一路径）。
        if make_variables.get("ROOT_TEMPLATE", "0") == "1":
            suffix += "-root-template"
    relative = Path("output") / "obj" / mode / suffix
    _validate_relative_path(relative)
    bundle_suffix = f"{architecture}-{toolchain}-production-{make_variables['ROOT_IMAGE_PROFILE']}"
    if make_variables["ROOT_FIXTURE_EXIT_AFTER_READY"] == "1":
        bundle_suffix += "-acceptance-completion"
    if make_variables["PRODUCTION_SMOKE_INJECT_MASK"] != "0":
        bundle_suffix += f"-smoke-i{make_variables['PRODUCTION_SMOKE_INJECT_MASK']}"
    if make_variables["VTD_DENY_ALL_ACTIVATION"] == "1":
        bundle_suffix += "-vtd-deny-all"
    elif external:
        bundle_suffix += "-external-root"
    if make_variables.get("ROOT_TEMPLATE", "0") == "1":
        bundle_suffix += "-root-template"
    bundle_relative = (Path("output") / "bundle" / mode / bundle_suffix
                       if external and make_variables["QEMU_INTEGRATION_TEST"] != "1"
                       else relative)
    record: dict[str, object] = {
        "schema": "scaffold.build-output-namespace.v1",
        "scope": "anchored-repository-root",
        "object_dir": relative.as_posix(),
        "bundle_object_dir": bundle_relative.as_posix(),
    }
    return BuildOutputNamespace(
        identity=common.value_identity(record),
        object_dir=common.REPO_ROOT / relative,
        relative_object_dir=relative.as_posix(),
        record=record,
    )


@contextlib.contextmanager
def namespace_lock(
    namespace: BuildOutputNamespace,
    *,
    exclusive: bool,
    timeout_seconds: float = LOCK_TIMEOUT_SECONDS,
) -> Iterator[None]:
    if exclusive:
        _initialize_lock(namespace)
    descriptor = _open_existing_lock(namespace.lock_path)
    try:
        operation = fcntl.F_WRLCK if exclusive else fcntl.F_RDLCK
        deadline = time.monotonic() + timeout_seconds
        request = struct.pack(_FLOCK_FORMAT, operation, os.SEEK_SET, 0, 0, 0)
        while True:
            try:
                fcntl.fcntl(descriptor, fcntl.F_OFD_SETLK, request)
                break
            except BlockingIOError as error:
                if time.monotonic() >= deadline:
                    kind = "writer" if exclusive else "consumer"
                    raise BuildOutputError(
                        f"build output namespace lock timed out for {kind}: {namespace.relative_object_dir}"
                    ) from error
                time.sleep(0.05)
        try:
            yield
        finally:
            unlock = struct.pack(
                _FLOCK_FORMAT, fcntl.F_UNLCK, os.SEEK_SET, 0, 0, 0,
            )
            fcntl.fcntl(descriptor, fcntl.F_OFD_SETLK, unlock)
    finally:
        os.close(descriptor)


@contextlib.contextmanager
def named_exclusive_lock(
    domain: str,
    identity: str,
    *,
    timeout_seconds: float = LOCK_TIMEOUT_SECONDS,
) -> Iterator[None]:
    if re.fullmatch(r"[a-z][a-z0-9-]{0,31}", domain) is None \
            or re.fullmatch(r"[0-9a-f]{64}", identity) is None:
        raise BuildOutputError("named lock domain or identity is invalid")
    lock_path = (
        common.REPO_ROOT / "output" / "scaffold-workspace" / domain
        / "locks" / f"{identity}.lock"
    )
    _initialize_lock_path(lock_path)
    descriptor = os.open(lock_path, os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        _validate_lock_fd(descriptor)
        _acquire_fd_lock(descriptor, fcntl.F_WRLCK, timeout_seconds)
        try:
            yield
        finally:
            unlock = struct.pack(
                _FLOCK_FORMAT, fcntl.F_UNLCK, os.SEEK_SET, 0, 0, 0,
            )
            fcntl.fcntl(descriptor, fcntl.F_OFD_SETLK, unlock)
    finally:
        os.close(descriptor)


def snapshot_build_result(
    namespace: BuildOutputNamespace,
    build_result_path: Path,
    *,
    profile: str,
    build_identity: str,
    required_roles: tuple[str, ...],
    snapshot_root: Path,
) -> dict[str, object]:
    if snapshot_root.exists():
        raise BuildOutputError(f"build snapshot root already exists: {snapshot_root}")
    with namespace_lock(namespace, exclusive=False):
        result = _read_build_result(build_result_path)
        _validate_build_result(result, namespace, profile, build_identity)
        artifacts = result.get("artifacts")
        assert isinstance(artifacts, list)
        by_role = {
            str(item["role"]): item
            for item in artifacts
            if isinstance(item, dict) and isinstance(item.get("role"), str)
        }
        if len(by_role) != len(artifacts):
            raise BuildOutputError("BuildResult contains duplicate or invalid artifact roles")
        missing = [role for role in required_roles if role not in by_role]
        if missing:
            raise BuildOutputError(
                f"BuildResult lacks required artifact roles: {', '.join(missing)}"
            )
        closure = None
        if "root-bundle" in by_role:
            try:
                closure = kernel_closure.validate(result.get("kernel_closure"), artifacts)
            except ValueError as error:
                raise BuildOutputError(str(error)) from error
        snapshot_root.mkdir(parents=True, exist_ok=False)
        copied: list[dict[str, object]] = []
        try:
            for role in required_roles:
                if re.fullmatch(r"[a-z0-9-]+", role) is None:
                    raise BuildOutputError(f"invalid artifact role: {role}")
                source_record = by_role[role]
                source_path = _artifact_source_path(source_record, namespace)
                destination = snapshot_root / role
                observed = _copy_verified_file(source_path, destination, source_record)
                copied.append({
                    "role": role,
                    "path": str(destination.relative_to(common.REPO_ROOT)),
                    "bytes": observed["bytes"],
                    "sha256": observed["sha256"],
                })
            manifest = {
                "schema": "scaffold.build-artifact-snapshot.v1",
                "build_identity": build_identity,
                "build_output_namespace_identity": namespace.identity,
                "repository": result["repository"],
                "artifacts": copied,
                "kernel_closure": closure,
            }
            manifest["identity"] = common.value_identity(manifest)
            common.write_json(snapshot_root / "manifest.json", manifest)
            os.chmod(snapshot_root / "manifest.json", 0o400)
            _verify_snapshot(manifest, snapshot_root)
        except BaseException:
            shutil.rmtree(snapshot_root, ignore_errors=True)
            raise
    snapshotted = dict(result)
    snapshotted["artifacts"] = copied
    snapshotted["build_snapshot"] = manifest
    return snapshotted


def _validate_relative_path(path: Path) -> None:
    if path.is_absolute() or not path.parts or path.parts[:2] != ("output", "obj"):
        raise BuildOutputError("build object directory must be under output/obj")
    if any(part in {"", ".", ".."} or _PATH_SEGMENT.fullmatch(part) is None for part in path.parts):
        raise BuildOutputError("build object directory is not canonical")


def _initialize_lock(namespace: BuildOutputNamespace) -> None:
    _initialize_lock_path(namespace.lock_path)


def _initialize_lock_path(lock_path: Path) -> None:
    output = common.REPO_ROOT / "output"
    output.mkdir(mode=0o700, exist_ok=True)
    init_path = output / ".scaffold-build-workspace-init.lock"
    init_fd = os.open(
        init_path,
        os.O_RDWR | os.O_CREAT | os.O_CLOEXEC | os.O_NOFOLLOW,
        0o600,
    )
    try:
        _validate_lock_fd(init_fd)
        _acquire_fd_lock(init_fd, fcntl.F_WRLCK, LOCK_TIMEOUT_SECONDS)
        lock_parent = lock_path.parent
        current = output
        for part in lock_parent.relative_to(output).parts:
            current = current / part
            current.mkdir(mode=0o700, exist_ok=True)
            metadata = current.lstat()
            if metadata.st_uid == os.geteuid() and stat.S_ISDIR(metadata.st_mode) \
                    and metadata.st_mode & 0o077:
                os.chmod(current, 0o700)
        _validate_managed_path(lock_parent)
        lock_fd = os.open(
            lock_path,
            os.O_RDWR | os.O_CREAT | os.O_CLOEXEC | os.O_NOFOLLOW,
            0o600,
        )
        try:
            _validate_lock_fd(lock_fd)
            os.fsync(lock_fd)
        finally:
            os.close(lock_fd)
        common.fsync_directory(lock_parent)
    finally:
        os.close(init_fd)


def _validate_managed_path(path: Path) -> None:
    relative = path.relative_to(common.REPO_ROOT)
    current = common.REPO_ROOT
    for index, part in enumerate(relative.parts):
        current = current / part
        metadata = current.lstat()
        if stat.S_ISLNK(metadata.st_mode) or not stat.S_ISDIR(metadata.st_mode):
            raise BuildOutputError(f"managed build path is not an ordinary directory: {current}")
        if metadata.st_uid != os.geteuid() or (index > 0 and metadata.st_mode & 0o077):
            raise BuildOutputError(f"managed build path has unsafe ownership or mode: {current}")


def _validate_lock_fd(descriptor: int) -> None:
    metadata = os.fstat(descriptor)
    if not stat.S_ISREG(metadata.st_mode) or metadata.st_uid != os.geteuid() \
            or metadata.st_nlink != 1:
        raise BuildOutputError("build lock inode has invalid type or owner")
    if stat.S_IMODE(metadata.st_mode) != 0o600:
        raise BuildOutputError("build lock inode mode is not exact 0600")
    flags = fcntl.fcntl(descriptor, fcntl.F_GETFD)
    if not flags & fcntl.FD_CLOEXEC:
        raise BuildOutputError("build lock fd is not close-on-exec")


def _open_existing_lock(lock_path: Path) -> int:
    descriptor = -1
    try:
        _validate_managed_path(lock_path.parent)
        before = lock_path.lstat()
        descriptor = os.open(
            lock_path, os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW,
        )
    except OSError as error:
        raise BuildOutputError(f"build lock is unavailable: {lock_path}") from error
    try:
        _validate_lock_fd(descriptor)
        opened = os.fstat(descriptor)
        after = lock_path.lstat()
        if (before.st_dev, before.st_ino) != (opened.st_dev, opened.st_ino) \
                or (after.st_dev, after.st_ino) != (opened.st_dev, opened.st_ino):
            raise BuildOutputError("build lock path changed during exact open")
        return descriptor
    except BaseException:
        os.close(descriptor)
        raise


def _acquire_fd_lock(descriptor: int, operation: int, timeout_seconds: float) -> None:
    request = struct.pack(
        _FLOCK_FORMAT, operation, os.SEEK_SET, 0, 0, 0,
    )
    deadline = time.monotonic() + timeout_seconds
    while True:
        try:
            fcntl.fcntl(descriptor, fcntl.F_OFD_SETLK, request)
            return
        except BlockingIOError as error:
            if time.monotonic() >= deadline:
                raise BuildOutputError("build workspace init lock timed out") from error
            time.sleep(0.05)


def _read_build_result(path: Path) -> dict[str, object]:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise BuildOutputError(f"could not read BuildResult: {error}") from error
    if not isinstance(value, dict):
        raise BuildOutputError("BuildResult must be a JSON object")
    return value


def _validate_build_result(
    result: dict[str, object],
    namespace: BuildOutputNamespace,
    profile: str,
    build_identity: str,
) -> None:
    if result.get("schema") != "scaffold.build-result.v1" \
            or result.get("status") != "PASS" \
            or result.get("profile") != profile \
            or result.get("build_identity") != build_identity:
        raise BuildOutputError("BuildResult identity or status mismatch")
    observed_namespace = result.get("build_output_namespace")
    if not isinstance(observed_namespace, dict) \
            or observed_namespace.get("identity") != namespace.identity \
            or observed_namespace.get("record") != namespace.record:
        raise BuildOutputError("BuildResult output namespace mismatch")
    current = common.git_identity()
    repository = result.get("repository")
    if not isinstance(repository, dict) \
            or repository.get("commit") != current.get("commit") \
            or repository.get("content_identity") != current.get("content_identity"):
        raise BuildOutputError("BuildResult repository identity mismatch")


def _artifact_source_path(
    record: dict[str, object],
    namespace: BuildOutputNamespace,
) -> Path:
    raw_path = record.get("path")
    if not isinstance(raw_path, str):
        raise BuildOutputError("BuildResult artifact path is invalid")
    path = common.REPO_ROOT / raw_path
    canonical_path = Path(os.path.abspath(path))
    try:
        relative = path.relative_to(common.REPO_ROOT)
    except ValueError as error:
        raise BuildOutputError("BuildResult artifact escapes repository") from error
    owner_dir = namespace.object_dir
    if record.get("role") == "root-bundle":
        owner_dir = common.REPO_ROOT / str(namespace.record["bundle_object_dir"])
    try:
        namespace_relative = canonical_path.relative_to(
            Path(os.path.abspath(owner_dir)),
        )
    except ValueError as error:
        raise BuildOutputError(
            "BuildResult artifact is outside locked build output namespace",
        ) from error
    if not namespace_relative.parts:
        raise BuildOutputError(
            "BuildResult artifact is outside locked build output namespace",
        )
    current = common.REPO_ROOT
    for part in relative.parts:
        current = current / part
        if current.is_symlink():
            raise BuildOutputError(f"BuildResult artifact path contains symlink: {raw_path}")
    return canonical_path


def _copy_verified_file(
    source: Path,
    destination: Path,
    expected: dict[str, object],
) -> dict[str, object]:
    source_fd = os.open(source, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
    destination_fd = -1
    try:
        before = os.fstat(source_fd)
        if not stat.S_ISREG(before.st_mode):
            raise BuildOutputError(f"BuildResult artifact is not an ordinary file: {source}")
        destination_fd = os.open(
            destination,
            os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC,
            0o600,
        )
        digest = hashlib.sha256()
        copied = 0
        while True:
            chunk = os.read(source_fd, 1024 * 1024)
            if not chunk:
                break
            digest.update(chunk)
            copied += len(chunk)
            view = memoryview(chunk)
            while view:
                written = os.write(destination_fd, view)
                view = view[written:]
        os.fsync(destination_fd)
        after = os.fstat(source_fd)
        observed_hash = digest.hexdigest()
        if (before.st_dev, before.st_ino, before.st_size, before.st_mtime_ns) != \
                (after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns):
            raise BuildOutputError(f"BuildResult artifact changed while copying: {source}")
        if copied != expected.get("bytes") or observed_hash != expected.get("sha256"):
            raise BuildOutputError(f"BuildResult artifact identity mismatch: {source}")
    finally:
        if destination_fd >= 0:
            os.close(destination_fd)
        os.close(source_fd)
    os.chmod(destination, 0o400)
    reopened = os.open(destination, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        metadata = os.fstat(reopened)
        if not stat.S_ISREG(metadata.st_mode) or metadata.st_size != copied:
            raise BuildOutputError(f"build snapshot readback failed: {destination}")
    finally:
        os.close(reopened)
    return {"bytes": copied, "sha256": observed_hash}


def _verify_snapshot(manifest: dict[str, object], snapshot_root: Path) -> None:
    artifacts = manifest.get("artifacts")
    if not isinstance(artifacts, list):
        raise BuildOutputError("build snapshot manifest is invalid")
    for item in artifacts:
        if not isinstance(item, dict) or not isinstance(item.get("role"), str):
            raise BuildOutputError("build snapshot artifact entry is invalid")
        path = snapshot_root / str(item["role"])
        metadata = path.lstat()
        if not stat.S_ISREG(metadata.st_mode) or metadata.st_mode & 0o222:
            raise BuildOutputError(f"build snapshot artifact is writable or invalid: {path}")
        if metadata.st_size != item.get("bytes") or common.sha256_file(path) != item.get("sha256"):
            raise BuildOutputError(f"build snapshot artifact readback mismatch: {path}")
