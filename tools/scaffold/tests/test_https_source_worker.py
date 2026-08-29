from __future__ import annotations

import itertools
import os
import socket
import unittest
from typing import Any

import https_source_worker
import prepare_model


CONTENT = b"exact HTTPS object"
SOURCE = prepare_model.parse_configured_source({
    "locator": "https://firmware.example:443/objects/firmware.fd",
})


class FakeSocket:
    def __init__(self, peer: tuple[object, ...], response: bytes = b",") -> None:
        self.peer = peer
        self.response = bytearray(response)
        self.sent = b""
        self.connected_to: tuple[object, ...] | None = None

    def settimeout(self, _timeout: float) -> None: pass
    def connect(self, address: tuple[object, ...]) -> None: self.connected_to = address
    def getpeername(self) -> tuple[object, ...]: return self.peer
    def sendall(self, data: bytes) -> None: self.sent += data
    def recv(self, size: int) -> bytes:
        result = bytes(self.response[:size])
        del self.response[:size]
        return result
    def close(self) -> None: pass


class TimeoutSocket(FakeSocket):
    def connect(self, address: tuple[object, ...]) -> None:
        del address
        raise socket.timeout


class FakeContext:
    def __init__(self, response: bytes) -> None:
        self.response = response
        self.server_name: str | None = None
        self.wrapped: FakeSocket | None = None

    def wrap_socket(self, raw: FakeSocket, *, server_hostname: str) -> FakeSocket:
        self.server_name = server_hostname
        self.wrapped = FakeSocket(raw.peer, self.response)
        return self.wrapped


def response(content: bytes = CONTENT, *, status: bytes = b"HTTP/1.1 200 OK",
             extra: tuple[bytes, ...] = ()) -> bytes:
    return b"\r\n".join((status, f"Content-Length: {len(content)}".encode(),
                          *extra, b"", content))


def ipv4(address: str) -> tuple[object, ...]:
    return (socket.AF_INET, socket.SOCK_STREAM, socket.IPPROTO_TCP, "", (address, 443))


class HttpsSourceWorkerTests(unittest.TestCase):
    def run_worker(
        self, payload: bytes, *, address: str = "1.1.1.1",
    ) -> tuple[https_source_worker.HttpsWorkerTerminal, bytes, Any]:
        body_read, body_write = os.pipe()
        context = FakeContext(payload)
        dependencies = https_source_worker._Dependencies(
            resolver=lambda *_args, **_kwargs: [ipv4(address)],
            socket_factory=lambda *_args: FakeSocket((address, 443)),
            context_factory=lambda: context,
            monotonic=lambda: next(itertools.repeat(100.0)),
        )
        try:
            terminal = https_source_worker.fetch_https_source(
                https_source_worker.HttpsSourceRequest(SOURCE, len(CONTENT), body_write),
                _dependencies=dependencies,
            )
        finally:
            os.close(body_write)
        content = os.read(body_read, len(CONTENT) + 2)
        os.close(body_read)
        return terminal, content, context

    def test_uses_system_context_body_pipe_exact_host_and_peer(self) -> None:
        terminal, content, context = self.run_worker(response())
        self.assertEqual((terminal.delivered, terminal.http_status), (len(CONTENT), 200))
        self.assertEqual(content, CONTENT)
        self.assertEqual(context.server_name, "firmware.example")
        self.assertIn(b"User-Agent: zero-scaffold-prepare/1\r\n", context.wrapped.sent)

    def test_request_has_no_staging_or_ca_selector(self) -> None:
        fields = set(https_source_worker.HttpsSourceRequest.__dataclass_fields__)
        self.assertEqual(fields, {"source", "expected_size", "body_fd"})

    def test_rejects_address_classes_peer_mismatch_and_dns_failure(self) -> None:
        for address in ("127.0.0.1", "10.0.0.1", "169.254.1.1", "224.0.0.1"):
            body_read, body_write = os.pipe()
            dependencies = https_source_worker._Dependencies(
                resolver=lambda *_args, address=address, **_kwargs: [ipv4(address)],
                socket_factory=lambda *_args: FakeSocket((address, 443)),
                context_factory=lambda: FakeContext(response()), monotonic=lambda: 100.0,
            )
            try:
                with self.subTest(address=address), self.assertRaises(
                    https_source_worker.HttpsSourceWorkerError,
                ) as raised:
                    https_source_worker.fetch_https_source(
                        https_source_worker.HttpsSourceRequest(SOURCE, len(CONTENT), body_write),
                        _dependencies=dependencies,
                    )
                self.assertEqual(raised.exception.reason, "ADDRESS_REJECTED")
            finally:
                os.close(body_read); os.close(body_write)

        body_read, body_write = os.pipe()
        context = FakeContext(response())
        dependencies = https_source_worker._Dependencies(
            resolver=lambda *_args, **_kwargs: [ipv4("10.0.0.1"), ipv4("1.1.1.1")],
            socket_factory=lambda *_args: FakeSocket(("1.1.1.1", 443)),
            context_factory=lambda: context, monotonic=lambda: 100.0,
        )
        try:
            terminal = https_source_worker.fetch_https_source(
                https_source_worker.HttpsSourceRequest(SOURCE, len(CONTENT), body_write),
                _dependencies=dependencies,
            )
            self.assertEqual(terminal.delivered, len(CONTENT))
        finally:
            os.close(body_read); os.close(body_write)

    def test_typed_http_truncated_and_oversized_failures(self) -> None:
        cases = (
            (response(status=b"HTTP/1.1 302 Found"), "HTTP_STATUS"),
            (response(extra=(b"Content-Encoding: gzip",)), "HTTP_PROTOCOL"),
            (response(CONTENT[:-1]), "TRUNCATED"),
            (response(CONTENT + b"x"), "OVERSIZED"),
        )
        for payload, reason in cases:
            body_read, body_write = os.pipe()
            context = FakeContext(payload)
            dependencies = https_source_worker._Dependencies(
                resolver=lambda *_args, **_kwargs: [ipv4("1.1.1.1")],
                socket_factory=lambda *_args: FakeSocket(("1.1.1.1", 443)),
                context_factory=lambda: context, monotonic=lambda: 100.0,
            )
            try:
                with self.subTest(reason=reason), self.assertRaises(
                    https_source_worker.HttpsSourceWorkerError,
                ) as raised:
                    https_source_worker.fetch_https_source(
                        https_source_worker.HttpsSourceRequest(SOURCE, len(CONTENT), body_write),
                        _dependencies=dependencies,
                    )
                self.assertEqual(raised.exception.reason, reason)
            finally:
                os.close(body_read); os.close(body_write)

    def test_header_values_reject_nul_illegal_ctl_and_del(self) -> None:
        for forbidden in (b"\x00", b"\x01", b"\x1f", b"\x7f"):
            with self.subTest(forbidden=forbidden), self.assertRaises(
                https_source_worker.HttpsSourceWorkerError,
            ) as raised:
                https_source_worker._validate_headers(
                    b"HTTP/1.1 200 OK\r\n"
                    + f"Content-Length: {len(CONTENT)}\r\n".encode()
                    + b"X-Test: before" + forbidden + b"after",
                    len(CONTENT),
                )
            self.assertEqual(raised.exception.reason, "HTTP_PROTOCOL")

        self.assertEqual(
            https_source_worker._validate_headers(
                b"HTTP/1.1 200 OK\r\n"
                + f"Content-Length: {len(CONTENT)}\r\n".encode()
                + b"X-Test: before\tafter",
                len(CONTENT),
            ),
            200,
        )

    def test_body_failure_reports_actual_pipe_delivery(self) -> None:
        for content, reason in (
            (CONTENT[:-1], "TRUNCATED"), (CONTENT + b"x", "OVERSIZED"),
        ):
            body_read, body_write = os.pipe()
            payload = b"HTTP/1.1 200 OK\r\n\r\n" + content
            context = FakeContext(payload)
            dependencies = https_source_worker._Dependencies(
                resolver=lambda *_args, **_kwargs: [ipv4("1.1.1.1")],
                socket_factory=lambda *_args: FakeSocket(("1.1.1.1", 443)),
                context_factory=lambda: context, monotonic=lambda: 100.0,
            )
            try:
                with self.subTest(reason=reason), self.assertRaises(
                    https_source_worker.HttpsSourceWorkerError,
                ) as raised:
                    https_source_worker.fetch_https_source(
                        https_source_worker.HttpsSourceRequest(
                            SOURCE, len(CONTENT), body_write,
                        ), _dependencies=dependencies,
                    )
                self.assertEqual(raised.exception.reason, reason)
                self.assertEqual(raised.exception.delivered, len(content))
            finally:
                os.close(body_read); os.close(body_write)

    def test_socket_timeout_is_exact_timeout_and_status_is_exact_three_digits(self) -> None:
        body_read, body_write = os.pipe()
        dependencies = https_source_worker._Dependencies(
            resolver=lambda *_args, **_kwargs: [ipv4("1.1.1.1")],
            socket_factory=lambda *_args: TimeoutSocket(("1.1.1.1", 443)),
            context_factory=lambda: FakeContext(response()), monotonic=lambda: 100.0,
        )
        try:
            with self.assertRaises(https_source_worker.HttpsSourceWorkerError) as raised:
                https_source_worker.fetch_https_source(
                    https_source_worker.HttpsSourceRequest(SOURCE, len(CONTENT), body_write),
                    _dependencies=dependencies,
                )
            self.assertEqual(raised.exception.reason, "TIMEOUT")
        finally:
            os.close(body_read); os.close(body_write)

        for status_line in (
            b"HTTP/1.1 200", b"HTTP/1.1 0200 Invalid", b"HTTP/1.1 20 Invalid",
            b"HTTP/1.1 600 Invalid",
        ):
            with self.subTest(status_line=status_line):
                body_read, body_write = os.pipe()
                context = FakeContext(response(status=status_line))
                dependencies = https_source_worker._Dependencies(
                    resolver=lambda *_args, **_kwargs: [ipv4("1.1.1.1")],
                    socket_factory=lambda *_args: FakeSocket(("1.1.1.1", 443)),
                    context_factory=lambda: context, monotonic=lambda: 100.0,
                )
                try:
                    with self.assertRaises(https_source_worker.HttpsSourceWorkerError) as raised:
                        https_source_worker.fetch_https_source(
                            https_source_worker.HttpsSourceRequest(
                                SOURCE, len(CONTENT), body_write,
                            ), _dependencies=dependencies,
                        )
                    self.assertEqual(raised.exception.reason, "HTTP_PROTOCOL")
                finally:
                    os.close(body_read); os.close(body_write)


if __name__ == "__main__":
    unittest.main()
