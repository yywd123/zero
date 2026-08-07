from __future__ import annotations

import hashlib
import json
import os
import selectors
import shlex
import signal
import subprocess
import sys
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import BinaryIO, Iterable, Mapping


REPO_ROOT = Path(__file__).resolve().parents[2]


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def new_run_id(kind: str) -> str:
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
    return f"{stamp}-{kind}-{os.getpid()}"


def make_result_dir(kind: str, run_id: str) -> Path:
    path = REPO_ROOT / "output" / "scaffold-results" / kind / run_id
    path.mkdir(parents=True, exist_ok=False)
    return path


def write_json(path: Path, value: object) -> None:
    temporary = path.with_name(f".{path.name}.{os.getpid()}.tmp")
    with temporary.open("w", encoding="utf-8") as stream:
        json.dump(value, stream, indent=2, sort_keys=True)
        stream.write("\n")
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)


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


def git_identity() -> dict[str, object]:
    commit = subprocess.run(
        ["git", "rev-parse", "HEAD"],
        cwd=REPO_ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    status = subprocess.run(
        ["git", "status", "--porcelain=v1", "--untracked-files=all"],
        cwd=REPO_ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return {
        "commit": commit.stdout.strip() if commit.returncode == 0 else "unknown",
        "dirty": bool(status.stdout),
        "status": status.stdout.splitlines(),
    }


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


def run_logged(
    argv: Iterable[str],
    log_path: Path,
    *,
    timeout: float | None = None,
    env: Mapping[str, str] | None = None,
    display: bool = True,
    termination_grace: float = 2.0,
) -> CommandResult:
    command = list(argv)
    started = time.monotonic()
    process = subprocess.Popen(
        command,
        cwd=REPO_ROOT,
        env=dict(env) if env is not None else None,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    timed_out = False
    assert process.stdout is not None
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)
    with log_path.open("wb") as log:
        try:
            while True:
                if timeout is not None and time.monotonic() - started > timeout:
                    timed_out = True
                    _signal_process_group(process, signal.SIGTERM)
                    try:
                        process.wait(timeout=termination_grace)
                    except subprocess.TimeoutExpired:
                        _signal_process_group(process, signal.SIGKILL)
                        process.wait()
                    _finish_process_group(process.pid, 0.2)
                    _drain_bounded(process.stdout, log, display, 1.0)
                    break
                for key, _ in selector.select(timeout=0.1):
                    chunk = os.read(key.fileobj.fileno(), 65536)
                    if chunk:
                        log.write(chunk)
                        log.flush()
                        if display:
                            sys.stdout.buffer.write(chunk)
                            sys.stdout.buffer.flush()
                if process.poll() is not None:
                    # Do not leave descendants holding the capture pipe after the
                    # transaction's owner has exited.
                    _finish_process_group(process.pid, 0.2)
                    _drain_bounded(process.stdout, log, display, 1.0)
                    break
        except KeyboardInterrupt:
            _signal_process_group(process, signal.SIGTERM)
            try:
                process.wait(timeout=termination_grace)
            except subprocess.TimeoutExpired:
                _signal_process_group(process, signal.SIGKILL)
                process.wait()
            _finish_process_group(process.pid, 0.2)
            _drain_bounded(process.stdout, log, display, 1.0)
            raise
        finally:
            selector.close()
            process.stdout.close()
    exit_code = process.wait()
    return CommandResult(
        argv=command,
        exit_code=exit_code,
        duration_seconds=round(time.monotonic() - started, 3),
        timed_out=timed_out,
    )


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


def _drain_bounded(stream: BinaryIO, log: BinaryIO, display: bool, timeout: float) -> None:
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
            log.write(chunk)
            if display:
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()
    finally:
        selector.close()


def print_result_path(path: Path) -> None:
    print(f"result: {path.relative_to(REPO_ROOT)}")


def shell_command(argv: Iterable[str]) -> str:
    return shlex.join(list(argv))
