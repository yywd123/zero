from __future__ import annotations

import errno
import fcntl
import json
import os
import selectors
import signal
import stat
import time
from collections.abc import Callable
from dataclasses import dataclass

import https_source_worker
import prepare_model
import prepare_store


MAX_TERMINAL_BYTES = 1024
_TERMINAL_REASONS = {
    "SUCCESS", "DNS_FAILED", "ADDRESS_REJECTED", "TLS_FAILED", "HTTP_STATUS",
    "HTTP_PROTOCOL", "TIMEOUT", "TRUNCATED", "OVERSIZED", "READ_FAILED",
    "WORKER_FAILED",
}
_PRE_BODY_FAILURE_REASONS = {
    "DNS_FAILED", "ADDRESS_REJECTED", "TLS_FAILED", "HTTP_STATUS", "HTTP_PROTOCOL",
}


class HttpsSourceSupervisorError(RuntimeError):
    def __init__(
        self, reason: str, message: str, *, observed_size: int = 0,
        observed_sha256: str | None = None, http_status: int | None = None,
    ) -> None:
        super().__init__(message)
        self.reason = reason
        self.observed_size = observed_size
        self.observed_sha256 = observed_sha256
        self.http_status = http_status


class HttpsSourceQuiesceError(RuntimeError):
    pass


@dataclass(frozen=True)
class HttpsFetchResult:
    observed_size: int
    http_status: int


def fetch_https_source(
    source: prepare_model.SourceDescriptor,
    identity: prepare_model.ResourceIdentity,
    staging_fd: int,
    *,
    timeout_seconds: float = https_source_worker.SOURCE_TIMEOUT_SECONDS,
    interrupt_check: Callable[[], None] | None = None,
    _worker: Callable[..., https_source_worker.HttpsWorkerTerminal] =
        https_source_worker.fetch_https_source,
) -> HttpsFetchResult:
    """Supervise one worker while remaining the sole staging-file writer."""
    if not isinstance(identity, prepare_model.ResourceIdentity):
        raise HttpsSourceSupervisorError("WORKER_FAILED", "resource identity is invalid")
    try:
        prepare_model.encode_resource_identity(identity)
    except prepare_model.PrepareModelError as error:
        raise HttpsSourceSupervisorError("WORKER_FAILED", "resource identity is invalid") from error
    _validate_staging(staging_fd)
    if not isinstance(timeout_seconds, (int, float)) or isinstance(timeout_seconds, bool) \
            or not 0 < timeout_seconds <= https_source_worker.SOURCE_TIMEOUT_SECONDS:
        raise HttpsSourceSupervisorError("WORKER_FAILED", "supervisor timeout is invalid")

    body_read, body_write = os.pipe2(os.O_CLOEXEC)
    terminal_read, terminal_write = os.pipe2(os.O_CLOEXEC)
    deadline = time.monotonic() + float(timeout_seconds)
    try:
        child = os.fork()
    except BaseException:
        for descriptor in (body_read, body_write, terminal_read, terminal_write):
            os.close(descriptor)
        raise
    if child == 0:
        os.close(body_read)
        os.close(terminal_read)
        _child_main(source, identity.size, body_write, terminal_write,
                    float(timeout_seconds), _worker)

    os.close(body_write)
    os.close(terminal_write)
    try:
        try:
            os.setpgid(child, child)
        except OSError as error:
            if error.errno not in {errno.EACCES, errno.ESRCH}:
                raise HttpsSourceSupervisorError("WORKER_FAILED", "worker group setup failed")
        observed, terminal = _collect_child(
            child, body_read, terminal_read, staging_fd, identity.size, deadline,
            interrupt_check,
        )
    except BaseException:
        try:
            _kill_and_wait(child)
        except BaseException as error:
            raise HttpsSourceQuiesceError("HTTPS worker quiesce failed") from error
        raise
    finally:
        os.close(body_read)
        os.close(terminal_read)

    if observed != identity.size or terminal.get("reason") != "SUCCESS" \
            or terminal.get("delivered") != observed:
        raise HttpsSourceSupervisorError("WORKER_FAILED", "worker success was inconsistent")
    status = _terminal_status(terminal)
    if status is None:
        raise HttpsSourceSupervisorError("WORKER_FAILED", "success lacks HTTP status")
    return HttpsFetchResult(observed, status)


def _child_main(
    source: prepare_model.SourceDescriptor, expected_size: int,
    body_write: int, terminal_write: int, timeout_seconds: float,
    worker: Callable[..., https_source_worker.HttpsWorkerTerminal],
) -> None:
    exit_code = 1
    try:
        os.setpgid(0, 0)
        _close_inherited_fds({body_write, terminal_write, 0, 1, 2})
        os.environ.clear()
        terminal = worker(
            https_source_worker.HttpsSourceRequest(source, expected_size, body_write),
            timeout_seconds=timeout_seconds,
        )
        record = {
            "delivered": terminal.delivered,
            "http_status": terminal.http_status,
            "reason": "SUCCESS",
        }
        exit_code = 0
    except https_source_worker.HttpsSourceWorkerError as error:
        record = {
            "delivered": error.delivered,
            "http_status": error.http_status,
            "reason": error.reason,
        }
    except BaseException:
        record = {"delivered": 0, "http_status": None, "reason": "WORKER_FAILED"}
    try:
        os.close(body_write)
        _write_all(terminal_write, _canonical_terminal(record))
    except BaseException:
        exit_code = 1
    finally:
        try:
            os.close(terminal_write)
        finally:
            os._exit(exit_code)


def _collect_child(
    child: int, body_read: int, terminal_read: int, staging_fd: int,
    expected_size: int, deadline: float, interrupt_check: Callable[[], None] | None,
) -> tuple[int, dict[str, object]]:
    selector = selectors.DefaultSelector()
    selector.register(body_read, selectors.EVENT_READ, "body")
    selector.register(terminal_read, selectors.EVENT_READ, "terminal")
    body_closed = terminal_closed = False
    terminal_bytes = bytearray()
    observed = 0
    wait_status: int | None = None
    try:
        while not (body_closed and terminal_closed and wait_status is not None):
            if interrupt_check is not None:
                interrupt_check()
            if wait_status is None:
                waited, status = os.waitpid(child, os.WNOHANG)
                if waited == child:
                    wait_status = status
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise HttpsSourceSupervisorError("TIMEOUT", "HTTPS worker timed out",
                                                 observed_size=observed)
            for key, _events in selector.select(min(remaining, 0.05)):
                chunk = os.read(key.fd, 65536)
                if key.data == "body":
                    if not chunk:
                        selector.unregister(body_read)
                        body_closed = True
                    else:
                        allowed = expected_size + 1 - observed
                        data = chunk[:allowed]
                        if observed < expected_size:
                            _write_staging_all(
                                staging_fd, data[:expected_size - observed],
                            )
                        observed += len(data)
                        if len(chunk) > allowed or observed > expected_size:
                            raise HttpsSourceSupervisorError(
                                "OVERSIZED", "HTTPS body exceeded expected size",
                                observed_size=expected_size + 1,
                            )
                elif not chunk:
                    selector.unregister(terminal_read)
                    terminal_closed = True
                else:
                    terminal_bytes.extend(chunk)
                    if len(terminal_bytes) > MAX_TERMINAL_BYTES:
                        raise HttpsSourceSupervisorError("WORKER_FAILED", "terminal is oversized")
        assert wait_status is not None
        terminal = _parse_terminal(bytes(terminal_bytes))
        reason = str(terminal["reason"])
        delivered_value = terminal["delivered"]
        assert isinstance(delivered_value, int)
        delivered = delivered_value
        exit_code = os.waitstatus_to_exitcode(wait_status)
        if delivered != observed or (observed > 0 and reason in _PRE_BODY_FAILURE_REASONS):
            raise HttpsSourceSupervisorError(
                "WORKER_FAILED", "worker terminal contradicts observed body",
                observed_size=observed, http_status=_terminal_status(terminal),
            )
        if reason == "SUCCESS":
            if exit_code != 0:
                raise HttpsSourceSupervisorError(
                    "WORKER_FAILED", "worker success exit was inconsistent",
                    observed_size=observed, http_status=_terminal_status(terminal),
                )
            return observed, terminal
        if exit_code == 0:
            raise HttpsSourceSupervisorError(
                "WORKER_FAILED", "worker failure exit was inconsistent",
                observed_size=observed, http_status=_terminal_status(terminal),
            )
        else:
            raise HttpsSourceSupervisorError(
                reason, "HTTPS worker failed", observed_size=observed,
                http_status=_terminal_status(terminal),
            )
    finally:
        selector.close()


def _canonical_terminal(record: dict[str, object]) -> bytes:
    return json.dumps(record, sort_keys=True, separators=(",", ":")).encode("ascii")


def _parse_terminal(data: bytes) -> dict[str, object]:
    try:
        value = json.loads(data.decode("ascii"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise HttpsSourceSupervisorError("WORKER_FAILED", "terminal is malformed") from error
    if not isinstance(value, dict) or set(value) != {"delivered", "http_status", "reason"} \
            or _canonical_terminal(value) != data \
            or not isinstance(value["delivered"], int) \
            or isinstance(value["delivered"], bool) \
            or value["delivered"] < 0 \
            or not isinstance(value["reason"], str) \
            or value["reason"] not in _TERMINAL_REASONS \
            or (value["http_status"] is not None and (
                not isinstance(value["http_status"], int)
                or isinstance(value["http_status"], bool)
                or not 100 <= value["http_status"] <= 599
            )):
        raise HttpsSourceSupervisorError("WORKER_FAILED", "terminal is malformed")
    return value


def _terminal_status(terminal: dict[str, object]) -> int | None:
    status = terminal.get("http_status")
    return status if isinstance(status, int) and not isinstance(status, bool) else None


def _validate_staging(descriptor: int) -> None:
    try:
        metadata = os.fstat(descriptor)
        flags = fcntl.fcntl(descriptor, fcntl.F_GETFL)
    except OSError as error:
        raise HttpsSourceSupervisorError("READ_FAILED", "staging file is unavailable") from error
    if not stat.S_ISREG(metadata.st_mode) or metadata.st_size != 0 \
            or flags & os.O_ACCMODE == os.O_RDONLY:
        raise HttpsSourceSupervisorError("READ_FAILED", "staging file is unsafe")


def _close_inherited_fds(allowed: set[int]) -> None:
    for name in os.listdir("/proc/self/fd"):
        descriptor = int(name)
        if descriptor in allowed:
            continue
        try:
            os.close(descriptor)
        except OSError as error:
            if error.errno != errno.EBADF:
                raise


def _kill_and_wait(child: int) -> None:
    try:
        os.killpg(child, signal.SIGKILL)
    except ProcessLookupError:
        try:
            os.kill(child, signal.SIGKILL)
        except ProcessLookupError:
            pass
    try:
        os.waitpid(child, 0)
    except ChildProcessError:
        pass


def _write_all(descriptor: int, data: bytes) -> None:
    view = memoryview(data)
    while view:
        written = os.write(descriptor, view)
        if written <= 0:
            raise HttpsSourceSupervisorError("READ_FAILED", "write made no progress")
        view = view[written:]


def _write_staging_all(descriptor: int, data: bytes) -> None:
    view = memoryview(data)
    while view:
        try:
            written = os.write(descriptor, view)
        except OSError as error:
            raise prepare_store.PreparePublicationError(
                "failed to write HTTPS body to staging",
            ) from error
        if written <= 0:
            raise prepare_store.PreparePublicationError(
                "HTTPS staging write made no progress",
            )
        view = view[written:]
