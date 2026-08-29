from __future__ import annotations

import fcntl
import hashlib
import json
import os
import platform
import selectors
import shlex
import shutil
import signal
import stat
import subprocess
import sys
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, BinaryIO, Callable, Iterable, Mapping


REPO_ROOT = Path(__file__).resolve().parents[2]
RUNNER_ENV_ALLOWLIST = ("HOME", "LANG", "LC_ALL", "PATH", "TMPDIR")


class HostTerminationInterrupt(KeyboardInterrupt):
    """Typed top-level interruption requested by the host environment."""


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def new_run_id(kind: str) -> str:
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
    return f"{stamp}-{kind}-{os.getpid()}"


def make_result_dir(kind: str, run_id: str) -> Path:
    if any(not value or value in {".", ".."} or "/" in value for value in (kind, run_id)):
        raise ValueError("result directory component is invalid")
    path = REPO_ROOT / "output" / "scaffold-results" / kind / run_id
    descriptor = os.open(
        REPO_ROOT, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
    )
    try:
        for index, component in enumerate(("output", "scaffold-results", kind, run_id)):
            descriptor = _open_or_durable_create_directory(
                descriptor, component, exclusive=index == 3,
            )
    finally:
        os.close(descriptor)
    return path


def _open_or_durable_create_directory(parent: int, name: str, *, exclusive: bool) -> int:
    try:
        os.mkdir(name, dir_fd=parent)
    except FileExistsError:
        if exclusive:
            raise
    descriptor = os.open(
        name, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW,
        dir_fd=parent,
    )
    try:
        metadata = os.fstat(descriptor)
        pathname = os.stat(name, dir_fd=parent, follow_symlinks=False)
        if not stat.S_ISDIR(metadata.st_mode) or (metadata.st_dev, metadata.st_ino) != \
                (pathname.st_dev, pathname.st_ino):
            raise OSError(f"result directory changed during anchored readback: {name}")
        os.fsync(descriptor)
        os.fsync(parent)
        readback = os.stat(name, dir_fd=parent, follow_symlinks=False)
        if (metadata.st_dev, metadata.st_ino) != (readback.st_dev, readback.st_ino):
            raise OSError(f"result directory changed after durable creation: {name}")
    except BaseException:
        os.close(descriptor)
        raise
    os.close(parent)
    return descriptor


def write_json(path: Path, value: object) -> None:
    temporary = path.with_name(f".{path.name}.{os.getpid()}.tmp")
    with temporary.open("w", encoding="utf-8") as stream:
        json.dump(value, stream, indent=2, sort_keys=True)
        stream.write("\n")
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)
    fsync_directory(path.parent)


def fsync_directory(path: Path) -> None:
    descriptor = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def durable_copy(source: Path, destination: Path) -> None:
    temporary = destination.with_name(f".{destination.name}.{os.getpid()}.tmp")
    with source.open("rb") as input_stream, temporary.open("wb") as output_stream:
        shutil.copyfileobj(input_stream, output_stream)
        output_stream.flush()
        os.fsync(output_stream.fileno())
    temporary.replace(destination)
    fsync_directory(destination.parent)


def durable_marker(path: Path) -> None:
    temporary = path.with_name(f".{path.name}.{os.getpid()}.tmp")
    with temporary.open("wb") as stream:
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)
    fsync_directory(path.parent)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def file_identity(path: Path) -> dict[str, object]:
    return {
        "path": str(path.relative_to(REPO_ROOT)),
        "bytes": path.stat().st_size,
        "sha256": sha256_file(path),
    }


def canonical_json(value: object) -> bytes:
    return (json.dumps(value, sort_keys=True, separators=(",", ":")) + "\n").encode("utf-8")


def value_identity(value: object) -> str:
    return hashlib.sha256(canonical_json(value)).hexdigest()


def controlled_environment() -> dict[str, str]:
    return {key: os.environ[key] for key in RUNNER_ENV_ALLOWLIST if key in os.environ}


def host_identity() -> dict[str, object]:
    cpu: dict[str, str] = {}
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.is_file():
        for line in cpuinfo.read_text(encoding="utf-8", errors="replace").splitlines():
            key, separator, value = line.partition(":")
            key = key.strip()
            if separator and key in (
                    "vendor_id", "cpu family", "model", "model name", "stepping", "microcode"):
                cpu[key.replace(" ", "_")] = value.strip()
            if key == "processor" and cpu:
                break
    modules: dict[str, object] = {}
    for name in ("kvm", "kvm_intel", "kvm_amd"):
        module = Path("/sys/module") / name
        if not module.is_dir():
            continue
        parameters: dict[str, str] = {}
        parameter_dir = module / "parameters"
        if parameter_dir.is_dir():
            for parameter in sorted(parameter_dir.iterdir()):
                try:
                    parameters[parameter.name] = parameter.read_text(
                        encoding="utf-8", errors="replace").strip()
                except OSError:
                    continue
        modules[name] = {"parameters": parameters}
    uname = platform.uname()
    return {
        "system": uname.system,
        "release": uname.release,
        "machine": uname.machine,
        "cpu": cpu,
        "kvm_modules": modules,
    }


def git_identity(root: Path = REPO_ROOT) -> dict[str, object]:
    commit = subprocess.run(
        ["git", "--no-replace-objects", "rev-parse", "HEAD"],
        cwd=root,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    status = subprocess.run(
        ["git", "--no-replace-objects", "status", "--porcelain=v1", "--untracked-files=all"],
        cwd=root,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    content_identity = _git_content_identity(root)
    return {
        "commit": commit.stdout.strip() if commit.returncode == 0 else "unknown",
        "dirty": bool(status.stdout),
        "status": status.stdout.splitlines(),
        "content_identity": content_identity,
    }


def _git_content_identity(root: Path = REPO_ROOT) -> str:
    digest = hashlib.sha256()
    diff = subprocess.run(
        ["git", "--no-replace-objects", "diff", "--binary", "HEAD", "--"],
        cwd=root,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    if diff.returncode != 0:
        return "unavailable"
    digest.update(b"tracked\0")
    digest.update(diff.stdout)
    untracked = subprocess.run(
        ["git", "--no-replace-objects", "ls-files", "--others", "--exclude-standard", "-z"],
        cwd=root,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    if untracked.returncode != 0:
        return "unavailable"
    for raw_path in sorted(path for path in untracked.stdout.split(b"\0") if path):
        digest.update(b"untracked\0")
        digest.update(raw_path)
        digest.update(b"\0")
        path = root / os.fsdecode(raw_path)
        if not path.is_file():
            digest.update(b"non-file\0")
            continue
        with path.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
    return digest.hexdigest()


def command_identity(argv: list[str]) -> str:
    try:
        result = subprocess.run(
            argv, cwd=REPO_ROOT, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, check=False, timeout=10,
        )
    except (OSError, subprocess.TimeoutExpired):
        return "unavailable"
    first_line = result.stdout.splitlines()[0] if result.stdout else "unavailable"
    return first_line


@dataclass(frozen=True)
class CommandResult:
    argv: list[str]
    exit_code: int
    duration_seconds: float
    timed_out: bool


def spawn_process(
    argv: Iterable[str],
    *,
    env: Mapping[str, str] | None = None,
    stdout: Any = None,
    stderr: Any = None,
    start_new_session: bool = True,
    process_group: int | None = None,
    pass_fds: tuple[int, ...] = (),
) -> subprocess.Popen[bytes]:
    _validate_pass_fds(pass_fds)
    return subprocess.Popen(
        list(argv), cwd=REPO_ROOT, env=env, stdout=stdout, stderr=stderr,
        start_new_session=start_new_session, process_group=process_group,
        pass_fds=pass_fds,
    )


def wait_process_group(
    process: subprocess.Popen[bytes],
    *,
    timeout: float,
    descendant_grace: float = 0.2,
) -> int:
    try:
        status = process.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        return terminate_process_group(
            process, timeout=timeout, descendant_grace=descendant_grace,
        )
    _finish_process_group(process.pid, descendant_grace)
    return status


def terminate_process_group(
    process: subprocess.Popen[bytes],
    *,
    timeout: float,
    descendant_grace: float = 0.2,
) -> int:
    _signal_process_group(process, signal.SIGTERM)
    try:
        status = process.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        _signal_process_group(process, signal.SIGKILL)
        status = process.wait()
    _finish_process_group(process.pid, descendant_grace)
    return status


def _validate_pass_fds(pass_fds: tuple[int, ...]) -> None:
    if not isinstance(pass_fds, tuple):
        raise ValueError("pass_fds must be a tuple")
    if any(not isinstance(fd, int) or isinstance(fd, bool) or fd < 0 for fd in pass_fds):
        raise ValueError("pass_fds must contain only non-negative integer descriptors")
    if len(set(pass_fds)) != len(pass_fds):
        raise ValueError("pass_fds must contain unique descriptors")
    for fd in pass_fds:
        try:
            descriptor_flags = fcntl.fcntl(fd, fcntl.F_GETFD)
        except OSError as error:
            raise ValueError(f"pass_fds contains an invalid descriptor: {fd}") from error
        if descriptor_flags != fcntl.FD_CLOEXEC:
            raise ValueError(f"pass_fds descriptor {fd} must have exact FD_CLOEXEC flags")


def run_command(
    argv: Iterable[str],
    *,
    env: Mapping[str, str] | None = None,
    echo: bool = True,
    output_mode: str | None = None,
    log_path: Path = None,
    execution_timeout: float | None = None,
    termination_timeout: float = 2.0,
    timeout_handler: Callable[[], None] | None = None,
    process_started_handler: Callable[[subprocess.Popen[bytes]], None] | None = None,
    start_new_session: bool = True,
    process_group: int | None = None,
    foreground_terminal: bool = False,
    pass_fds: tuple[int, ...] = (),
) -> CommandResult:
    if output_mode is None:
        output_mode = "live" if echo else "quiet"
    if output_mode not in ("live", "on-failure", "quiet"):
        raise ValueError(f"invalid output mode: {output_mode}")
    if output_mode == "on-failure" and log_path is None:
        raise ValueError("on-failure output requires a log path")
    echo_live = output_mode == "live"
    command = list(argv)
    child_env = dict(env) if env is not None else dict(os.environ)
    if "SCAFFOLD_TERM_COLOR" not in child_env and sys.stdout.isatty():
        child_env["SCAFFOLD_TERM_COLOR"] = "always"
    started = time.monotonic()
    process = spawn_process(
        command,
        env=child_env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        start_new_session=start_new_session,
        process_group=process_group,
        pass_fds=pass_fds,
    )
    try:
        if process_started_handler is not None:
            process_started_handler(process)
    except BaseException:
        terminate_process_group(process, timeout=termination_timeout)
        if process.stdout is not None:
            process.stdout.close()
        raise
    terminal_fd = sys.stdin.fileno() if foreground_terminal and sys.stdin.isatty() else None
    original_foreground = os.tcgetpgrp(terminal_fd) if terminal_fd is not None else None
    if terminal_fd is not None:
        _set_terminal_foreground(terminal_fd, process.pid)
    timed_out = False
    assert process.stdout is not None
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)
    try:
        log = None if log_path is None else log_path.open("wb")
        while True:
            if execution_timeout is not None and time.monotonic() - started > execution_timeout:
                timed_out = True
                if timeout_handler is not None:
                    graceful_shutdown_requested = False
                    try:
                        timeout_handler()
                    except Exception:
                        pass
                    else:
                        graceful_shutdown_requested = True
                    if graceful_shutdown_requested:
                        try:
                            process.wait(timeout=termination_timeout)
                        except subprocess.TimeoutExpired:
                            pass
                        else:
                            _finish_process_group(process.pid, 0.2)
                            _drain_bounded(process.stdout, log, echo_live, 1.0)
                            break
                terminate_process_group(process, timeout=termination_timeout)
                _drain_bounded(process.stdout, log, echo_live, 1.0)
                break
            for key, _ in selector.select(timeout=0.1):
                chunk = os.read(key.fileobj.fileno(), 65536)
                if chunk:
                    if log:
                        log.write(chunk)
                        log.flush()
                    if echo_live:
                        sys.stdout.buffer.write(chunk)
                        sys.stdout.buffer.flush()
            if process.poll() is not None:
                # Do not leave descendants holding the capture pipe after the
                # transaction's owner has exited.
                _finish_process_group(process.pid, 0.2)
                _drain_bounded(process.stdout, log, echo_live, 1.0)
                break
    except KeyboardInterrupt:
        terminate_process_group(process, timeout=termination_timeout)
        _drain_bounded(process.stdout, log, echo_live, 1.0)
        raise
    finally:
        if terminal_fd is not None and original_foreground is not None:
            _set_terminal_foreground(terminal_fd, original_foreground)
        if log is not None:
            log.close()
        selector.close()
        process.stdout.close()
    exit_code = process.wait()
    if output_mode == "on-failure" and (timed_out or exit_code != 0):
        assert log_path is not None
        try:
            sys.stdout.buffer.write(log_path.read_bytes())
            sys.stdout.buffer.flush()
        except OSError:
            pass
    return CommandResult(
        argv=command,
        exit_code=exit_code,
        duration_seconds=round(time.monotonic() - started, 3),
        timed_out=timed_out,
    )


def _set_terminal_foreground(fd: int, process_group: int) -> None:
    previous = signal.signal(signal.SIGTTOU, signal.SIG_IGN)
    try:
        os.tcsetpgrp(fd, process_group)
    finally:
        signal.signal(signal.SIGTTOU, previous)


def _signal_process_group(process: subprocess.Popen[bytes], sig: signal.Signals) -> None:
    try:
        os.killpg(process.pid, sig)
    except ProcessLookupError:
        pass


def _finish_process_group(pgid: int, grace: float) -> None:
    try:
        os.killpg(pgid, signal.SIGTERM)
    except ProcessLookupError:
        return
    deadline = time.monotonic() + grace
    while time.monotonic() < deadline:
        try:
            os.killpg(pgid, 0)
        except ProcessLookupError:
            return
        time.sleep(0.02)
    try:
        os.killpg(pgid, signal.SIGKILL)
    except ProcessLookupError:
        pass


def _drain_bounded(stream: BinaryIO, log: BinaryIO, echo: bool, timeout: float) -> None:
    selector = selectors.DefaultSelector()
    selector.register(stream, selectors.EVENT_READ)
    deadline = time.monotonic() + timeout
    try:
        while time.monotonic() < deadline:
            events = selector.select(timeout=max(0.0, deadline - time.monotonic()))
            if not events:
                return
            chunk = os.read(stream.fileno(), 65536)
            if not chunk:
                return
            if log:
                log.write(chunk)
            if echo:
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()
    finally:
        selector.close()


def print_result_path(path: Path) -> None:
    print(f"result: {path.relative_to(REPO_ROOT)}")


def shell_command(argv: Iterable[str]) -> str:
    return shlex.join(list(argv))
