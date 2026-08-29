from __future__ import annotations

import ipaddress
import os
import socket
import ssl
import stat
import time
from dataclasses import dataclass
from typing import Any, Callable, Sequence
from urllib.parse import urlsplit

import prepare_model


MAX_ADDRESSES = 8
MAX_RESPONSE_HEADER_BYTES = 16 * 1024
SOURCE_TIMEOUT_SECONDS = 30.0


class HttpsSourceWorkerError(RuntimeError):
    def __init__(
        self, reason: str, message: str, *, http_status: int | None = None,
        delivered: int = 0,
    ) -> None:
        super().__init__(message)
        self.reason = reason
        self.http_status = http_status
        self.delivered = delivered


@dataclass(frozen=True)
class HttpsSourceRequest:
    source: prepare_model.SourceDescriptor
    expected_size: int
    body_fd: int


@dataclass(frozen=True)
class HttpsWorkerTerminal:
    delivered: int
    http_status: int


@dataclass(frozen=True)
class _Candidate:
    family: int
    address: str
    port: int

    @property
    def sockaddr(self) -> tuple[object, ...]:
        return ((self.address, self.port, 0, 0) if self.family == socket.AF_INET6
                else (self.address, self.port))


@dataclass(frozen=True)
class _Dependencies:
    resolver: Callable[..., Sequence[tuple[object, ...]]]
    socket_factory: Callable[[int, int, int], Any]
    context_factory: Callable[[], Any]
    monotonic: Callable[[], float]


def fetch_https_source(
    request: HttpsSourceRequest,
    *,
    timeout_seconds: float = SOURCE_TIMEOUT_SECONDS,
    _dependencies: _Dependencies | None = None,
) -> HttpsWorkerTerminal:
    """Write at most size + 1 untrusted response-body bytes to a pipe."""
    dependencies = _dependencies or _default_dependencies()
    hostname, port, path, authority = _validate_request(request)
    if not isinstance(timeout_seconds, (int, float)) or isinstance(timeout_seconds, bool) \
            or not 0 < timeout_seconds <= SOURCE_TIMEOUT_SECONDS:
        raise HttpsSourceWorkerError("WORKER_FAILED", "HTTPS source timeout is invalid")

    deadline = dependencies.monotonic() + float(timeout_seconds)
    candidates = _resolve_candidates(dependencies.resolver, hostname, port)
    try:
        context = dependencies.context_factory()
    except (OSError, ssl.SSLError, ValueError) as error:
        raise HttpsSourceWorkerError("TLS_FAILED", "system CA context could not be loaded") from error

    tls_socket: Any | None = None
    last_reason = "ADDRESS_REJECTED"
    for candidate in candidates:
        raw_socket = dependencies.socket_factory(
            candidate.family, socket.SOCK_STREAM, socket.IPPROTO_TCP,
        )
        try:
            _set_timeout(raw_socket, deadline, dependencies.monotonic)
            raw_socket.connect(candidate.sockaddr)
            _verify_peer(raw_socket.getpeername(), candidate)
            _set_timeout(raw_socket, deadline, dependencies.monotonic)
            wrapped = context.wrap_socket(raw_socket, server_hostname=hostname)
            raw_socket = None
            _verify_peer(wrapped.getpeername(), candidate)
            tls_socket = wrapped
            break
        except HttpsSourceWorkerError as error:
            last_reason = error.reason
        except (socket.timeout, TimeoutError):
            last_reason = "TIMEOUT"
        except ssl.SSLError:
            last_reason = "TLS_FAILED"
        except OSError:
            last_reason = "READ_FAILED"
        finally:
            if raw_socket is not None:
                raw_socket.close()
    if tls_socket is None:
        raise HttpsSourceWorkerError(last_reason, "all accepted HTTPS addresses failed")

    try:
        _set_timeout(tls_socket, deadline, dependencies.monotonic)
        tls_socket.sendall((
             f"GET {path} HTTP/1.1\r\n"
             f"Host: {authority}\r\n"
             "User-Agent: zero-scaffold-prepare/1\r\n"
             "Accept: */*\r\n"
            "Accept-Encoding: identity\r\n"
            "Connection: close\r\n\r\n"
        ).encode("ascii"))
        delivered, status = _receive_response(
            tls_socket, request.body_fd, request.expected_size,
            deadline, dependencies.monotonic,
        )
        return HttpsWorkerTerminal(delivered=delivered, http_status=status)
    except HttpsSourceWorkerError:
        raise
    except (socket.timeout, TimeoutError) as error:
        raise HttpsSourceWorkerError("TIMEOUT", "HTTPS transfer timed out") from error
    except (OSError, ssl.SSLError) as error:
        raise HttpsSourceWorkerError("READ_FAILED", "HTTPS transfer failed") from error
    finally:
        tls_socket.close()


def _default_dependencies() -> _Dependencies:
    return _Dependencies(
        resolver=socket.getaddrinfo,
        socket_factory=socket.socket,
        context_factory=ssl.create_default_context,
        monotonic=time.monotonic,
    )


def _validate_request(request: HttpsSourceRequest) -> tuple[str, int, str, str]:
    if not isinstance(request, HttpsSourceRequest):
        raise HttpsSourceWorkerError("WORKER_FAILED", "HTTPS worker request type is invalid")
    source = request.source
    if not isinstance(source, prepare_model.SourceDescriptor) \
            or source.origin != "CONFIG" or source.kind != "https":
        raise HttpsSourceWorkerError("WORKER_FAILED", "worker requires a configured HTTPS source")
    try:
        kind, locator = prepare_model.parse_source_locator(source.locator, allow_https=True)
    except prepare_model.PrepareModelError as error:
        raise HttpsSourceWorkerError("WORKER_FAILED", "HTTPS locator is invalid") from error
    if kind != "https" or locator != source.locator \
            or not isinstance(request.expected_size, int) \
            or isinstance(request.expected_size, bool) \
            or not 0 < request.expected_size <= prepare_model.MAX_RESOURCE_SIZE:
        raise HttpsSourceWorkerError("WORKER_FAILED", "HTTPS worker request is invalid")
    try:
        metadata = os.fstat(request.body_fd)
    except OSError as error:
        raise HttpsSourceWorkerError("WORKER_FAILED", "body pipe is unavailable") from error
    if not stat.S_ISFIFO(metadata.st_mode):
        raise HttpsSourceWorkerError("WORKER_FAILED", "body fd is not a pipe")
    parsed = urlsplit(locator)
    assert parsed.hostname is not None and parsed.port is not None
    return parsed.hostname, parsed.port, parsed.path, parsed.netloc


def _resolve_candidates(
    resolver: Callable[..., Sequence[tuple[object, ...]]], hostname: str, port: int,
) -> tuple[_Candidate, ...]:
    try:
        records = resolver(hostname, port, family=socket.AF_UNSPEC,
                           type=socket.SOCK_STREAM, proto=socket.IPPROTO_TCP)
    except OSError as error:
        raise HttpsSourceWorkerError("DNS_FAILED", "HTTPS hostname resolution failed") from error
    candidates: list[_Candidate] = []
    seen: set[tuple[int, str, int]] = set()
    for record in records:
        try:
            candidate = _candidate_from_record(record, port)
        except HttpsSourceWorkerError as error:
            if error.reason == "ADDRESS_REJECTED":
                continue
            raise
        key = (candidate.family, candidate.address, candidate.port)
        if key not in seen:
            seen.add(key)
            candidates.append(candidate)
        if len(candidates) > MAX_ADDRESSES:
            raise HttpsSourceWorkerError("ADDRESS_REJECTED", "too many HTTPS addresses")
    if not candidates:
        raise HttpsSourceWorkerError("ADDRESS_REJECTED", "no acceptable HTTPS address")
    return tuple(candidates)


def _candidate_from_record(record: tuple[object, ...], port: int) -> _Candidate:
    if len(record) != 5:
        raise HttpsSourceWorkerError("ADDRESS_REJECTED", "resolver record is malformed")
    family, socktype, protocol, _name, sockaddr = record
    if not isinstance(family, int) or isinstance(family, bool) \
            or family not in {socket.AF_INET, socket.AF_INET6} \
            or socktype != socket.SOCK_STREAM \
            or protocol not in {0, socket.IPPROTO_TCP} or not isinstance(sockaddr, tuple):
        raise HttpsSourceWorkerError("ADDRESS_REJECTED", "resolver record is unsupported")
    expected_length = 2 if family == socket.AF_INET else 4
    if len(sockaddr) != expected_length or not isinstance(sockaddr[0], str) \
            or sockaddr[1] != port or (family == socket.AF_INET6 and sockaddr[2:] != (0, 0)):
        raise HttpsSourceWorkerError("ADDRESS_REJECTED", "resolver endpoint is malformed")
    try:
        address = ipaddress.ip_address(sockaddr[0])
    except ValueError as error:
        raise HttpsSourceWorkerError("ADDRESS_REJECTED", "resolver address is invalid") from error
    if address.version != (4 if family == socket.AF_INET else 6) \
            or str(address) != sockaddr[0] or address.is_loopback or address.is_unspecified \
            or address.is_multicast or address.is_link_local or address.is_private:
        raise HttpsSourceWorkerError("ADDRESS_REJECTED", "resolver address class is forbidden")
    return _Candidate(family, str(address), port)


def _verify_peer(peer: object, candidate: _Candidate) -> None:
    if not isinstance(peer, tuple) or len(peer) not in {2, 4} \
            or peer[:2] != (candidate.address, candidate.port) \
            or (candidate.family == socket.AF_INET6 and peer[2:] != (0, 0)):
        raise HttpsSourceWorkerError("ADDRESS_REJECTED", "connected peer was not selected")


def _set_timeout(stream: Any, deadline: float, monotonic: Callable[[], float]) -> None:
    remaining = deadline - monotonic()
    if remaining <= 0:
        raise HttpsSourceWorkerError("TIMEOUT", "HTTPS deadline expired")
    stream.settimeout(remaining)


def _receive_response(
    stream: Any, body_fd: int, expected_size: int,
    deadline: float, monotonic: Callable[[], float],
) -> tuple[int, int]:
    buffered = bytearray()
    while b"\r\n\r\n" not in buffered:
        if len(buffered) >= MAX_RESPONSE_HEADER_BYTES:
            raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS header is too large")
        _set_timeout(stream, deadline, monotonic)
        chunk = stream.recv(1)
        if not chunk:
            raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS header is truncated")
        buffered.extend(chunk)
    separator = buffered.index(b"\r\n\r\n")
    status = _validate_headers(bytes(buffered[:separator]), expected_size)
    delivered = 0
    pending = bytes(buffered[separator + 4:])
    try:
        while True:
            if pending:
                allowed = expected_size + 1 - delivered
                chunk = pending[:allowed]
                _write_all(body_fd, chunk, delivered)
                delivered += len(chunk)
                if len(pending) > allowed or delivered > expected_size:
                    raise HttpsSourceWorkerError(
                        "OVERSIZED", "HTTPS body is oversized", http_status=status,
                    )
            _set_timeout(stream, deadline, monotonic)
            pending = stream.recv(min(65536, expected_size + 1 - delivered))
            if not pending:
                break
        if delivered < expected_size:
            raise HttpsSourceWorkerError(
                "TRUNCATED", "HTTPS body is truncated", http_status=status,
            )
    except HttpsSourceWorkerError as error:
        raise HttpsSourceWorkerError(
            error.reason, str(error),
            http_status=error.http_status if error.http_status is not None else status,
            delivered=max(delivered, error.delivered),
        ) from error
    except (OSError, ssl.SSLError) as error:
        raise HttpsSourceWorkerError(
            "READ_FAILED", "HTTPS body read failed", http_status=status,
            delivered=delivered,
        ) from error
    return delivered, status


def _validate_headers(headers: bytes, expected_size: int) -> int:
    lines = headers.split(b"\r\n")
    parts = lines[0].split(b" ", 2) if lines else []
    if len(parts) != 3 or parts[0] != b"HTTP/1.1" or len(parts[1]) != 3 \
            or not parts[1].isascii() or not parts[1].isdigit() \
            or any(byte != 0x09 and not 0x20 <= byte <= 0x7e for byte in parts[2]):
        raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS status line is invalid")
    status = int(parts[1])
    if not 100 <= status <= 599:
        raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS status is out of range")
    if status != 200:
        raise HttpsSourceWorkerError("HTTP_STATUS", "HTTPS status is not 200",
                                     http_status=status)
    values: dict[bytes, list[bytes]] = {}
    for line in lines[1:]:
        if b":" not in line:
            raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS header is malformed")
        name, value = line.split(b":", 1)
        if not name or any(byte <= 0x20 or byte >= 0x7f for byte in name):
            raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS header name is invalid")
        if any((byte < 0x20 and byte != 0x09) or byte == 0x7f for byte in value):
            raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS header value is invalid")
        values.setdefault(name.lower(), []).append(value.strip())
    if b"transfer-encoding" in values or b"content-encoding" in values:
        raise HttpsSourceWorkerError("HTTP_PROTOCOL", "HTTPS response encoding is forbidden")
    lengths = values.get(b"content-length")
    if lengths is not None:
        if len(lengths) != 1 or not lengths[0].isdigit() \
                or (len(lengths[0]) > 1 and lengths[0].startswith(b"0")):
            raise HttpsSourceWorkerError("HTTP_PROTOCOL", "Content-Length is invalid")
        length = int(lengths[0])
        if length < expected_size:
            raise HttpsSourceWorkerError("TRUNCATED", "Content-Length is too small",
                                         http_status=status)
        if length > expected_size:
            raise HttpsSourceWorkerError("OVERSIZED", "Content-Length is too large",
                                         http_status=status)
    return status


def _write_all(descriptor: int, data: bytes, delivered: int) -> None:
    view = memoryview(data)
    written_total = 0
    while view:
        try:
            written = os.write(descriptor, view)
        except OSError as error:
            raise HttpsSourceWorkerError(
                "READ_FAILED", "body pipe write failed",
                delivered=delivered + written_total,
            ) from error
        if written <= 0:
            raise HttpsSourceWorkerError(
                "READ_FAILED", "body pipe made no progress",
                delivered=delivered + written_total,
            )
        written_total += written
        view = view[written:]
