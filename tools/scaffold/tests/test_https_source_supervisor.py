from __future__ import annotations

import hashlib
import errno
import os
import platform
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

import https_source_supervisor
import https_source_worker
import prepare_model
import prepare_store


CONTENT = b"supervised HTTPS object"
SOURCE = prepare_model.parse_configured_source({
    "locator": "https://firmware.example:443/objects/firmware.fd",
})
IDENTITY = prepare_model.ResourceIdentity(hashlib.sha256(CONTENT).hexdigest(), len(CONTENT))
FORBIDDEN_INODE: tuple[int, int] | None = None


def successful_worker(request: https_source_worker.HttpsSourceRequest, *, timeout_seconds: float
                      ) -> https_source_worker.HttpsWorkerTerminal:
    del timeout_seconds
    os.write(request.body_fd, CONTENT)
    return https_source_worker.HttpsWorkerTerminal(len(CONTENT), 200)


def prove_no_staging_worker(request: https_source_worker.HttpsSourceRequest, *, timeout_seconds: float
                            ) -> https_source_worker.HttpsWorkerTerminal:
    del timeout_seconds
    assert FORBIDDEN_INODE is not None
    for name in os.listdir("/proc/self/fd"):
        try:
            metadata = os.fstat(int(name))
        except OSError:
            continue
        if (metadata.st_dev, metadata.st_ino) == FORBIDDEN_INODE:
            raise RuntimeError("worker inherited staging inode")
    os.write(request.body_fd, CONTENT)
    return https_source_worker.HttpsWorkerTerminal(len(CONTENT), 200)


def failing_worker(request: https_source_worker.HttpsSourceRequest, *, timeout_seconds: float
                   ) -> https_source_worker.HttpsWorkerTerminal:
    del request, timeout_seconds
    raise https_source_worker.HttpsSourceWorkerError("TLS_FAILED", "injected")


def lying_pre_body_failure_worker(
    request: https_source_worker.HttpsSourceRequest, *, timeout_seconds: float,
) -> https_source_worker.HttpsWorkerTerminal:
    del timeout_seconds
    os.write(request.body_fd, CONTENT[:4])
    raise https_source_worker.HttpsSourceWorkerError(
        "TLS_FAILED", "injected after body write", delivered=4,
    )


def misreported_delivery_worker(
    request: https_source_worker.HttpsSourceRequest, *, timeout_seconds: float,
) -> https_source_worker.HttpsWorkerTerminal:
    del timeout_seconds
    os.write(request.body_fd, CONTENT[:4])
    raise https_source_worker.HttpsSourceWorkerError("READ_FAILED", "injected bad count")


def hanging_worker(request: https_source_worker.HttpsSourceRequest, *, timeout_seconds: float
                   ) -> https_source_worker.HttpsWorkerTerminal:
    del request, timeout_seconds
    time.sleep(10)
    raise AssertionError


@unittest.skipUnless(platform.system() == "Linux", "supervision requires Linux fork/procfs")
class HttpsSourceSupervisorTests(unittest.TestCase):
    def staging(self, root: Path) -> tuple[int, Path]:
        path = root / "candidate.part"
        return os.open(path, os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC, 0o600), path

    def test_supervisor_is_only_staging_writer_and_independently_verifies(self) -> None:
        global FORBIDDEN_INODE
        with tempfile.TemporaryDirectory() as directory:
            fd, path = self.staging(Path(directory))
            metadata = os.fstat(fd)
            FORBIDDEN_INODE = (metadata.st_dev, metadata.st_ino)
            result = https_source_supervisor.fetch_https_source(
                SOURCE, IDENTITY, fd, _worker=prove_no_staging_worker,
            )
            self.assertEqual(result.observed_size, len(CONTENT))
            self.assertEqual(path.read_bytes(), CONTENT)
            self.assertEqual(os.fstat(fd).st_size, len(CONTENT))
            os.close(fd)

    def test_supervisor_does_not_claim_content_hash_verification(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            fd, _path = self.staging(Path(directory))
            wrong = prepare_model.ResourceIdentity("0" * 64, len(CONTENT))
            result = https_source_supervisor.fetch_https_source(
                SOURCE, wrong, fd, _worker=successful_worker,
            )
            self.assertEqual(result.observed_size, len(CONTENT))
            os.close(fd)

    def test_worker_failure_and_timeout_are_killed_waited_and_typed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            fd, path = self.staging(Path(directory))
            with self.assertRaises(https_source_supervisor.HttpsSourceSupervisorError) as raised:
                https_source_supervisor.fetch_https_source(
                    SOURCE, IDENTITY, fd, _worker=failing_worker,
                )
            self.assertEqual(raised.exception.reason, "TLS_FAILED")
            os.close(fd)
        with tempfile.TemporaryDirectory() as directory:
            fd, path = self.staging(Path(directory))
            started = time.monotonic()
            with self.assertRaises(https_source_supervisor.HttpsSourceSupervisorError) as raised:
                https_source_supervisor.fetch_https_source(
                    SOURCE, IDENTITY, fd, timeout_seconds=0.1,
                    _worker=hanging_worker,
                )
            self.assertEqual(raised.exception.reason, "TIMEOUT")
            self.assertLess(time.monotonic() - started, 2.0)
            os.close(fd)

    def test_pre_body_failure_cannot_mask_observed_body_effect(self) -> None:
        for worker in (lying_pre_body_failure_worker, misreported_delivery_worker):
            with self.subTest(worker=worker.__name__), tempfile.TemporaryDirectory() as directory:
                fd, path = self.staging(Path(directory))
                with self.assertRaises(
                    https_source_supervisor.HttpsSourceSupervisorError,
                ) as raised:
                    https_source_supervisor.fetch_https_source(
                        SOURCE, IDENTITY, fd, _worker=worker,
                    )
                self.assertEqual(raised.exception.reason, "WORKER_FAILED")
                self.assertEqual(raised.exception.observed_size, 4)
                self.assertEqual(path.read_bytes(), CONTENT[:4])
                os.close(fd)

    def test_interrupt_callback_quiesces_worker_before_propagating(self) -> None:
        class Interrupted(Exception):
            pass

        checks = 0
        with tempfile.TemporaryDirectory() as directory:
            fd, path = self.staging(Path(directory))

            def check() -> None:
                nonlocal checks
                checks += 1
                if checks >= 2:
                    raise Interrupted

            started = time.monotonic()
            with self.assertRaises(Interrupted):
                https_source_supervisor.fetch_https_source(
                    SOURCE, IDENTITY, fd, timeout_seconds=1.0,
                    interrupt_check=check, _worker=hanging_worker,
                )
            self.assertLess(time.monotonic() - started, 2.0)
            os.fstat(fd)
            os.close(fd)

    def test_staging_write_failure_quiesces_worker_and_remains_publication_typed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            fd, path = self.staging(Path(directory))
            real_write = os.write

            def write(descriptor: int, data: bytes | memoryview) -> int:
                if descriptor == fd:
                    raise OSError(errno.ENOSPC, "injected")
                return real_write(descriptor, data)

            with mock.patch.object(https_source_supervisor.os, "write", side_effect=write), \
                    self.assertRaises(prepare_store.PreparePublicationError):
                https_source_supervisor.fetch_https_source(
                    SOURCE, IDENTITY, fd, _worker=successful_worker,
                )
            self.assertEqual(path.read_bytes(), b"")
            os.close(fd)


if __name__ == "__main__":
    unittest.main()
