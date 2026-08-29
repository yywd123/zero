from __future__ import annotations

import fcntl
import hashlib
import json
import os
import tempfile
import unittest

import prepared_input
from prepare_model import ResourceIdentity


SEALS = (
    fcntl.F_SEAL_WRITE
    | fcntl.F_SEAL_GROW
    | fcntl.F_SEAL_SHRINK
    | fcntl.F_SEAL_SEAL
)


class PreparedInputTests(unittest.TestCase):
    def test_prepares_flat_closed_record_and_exact_sealed_firmware(self) -> None:
        payload = b"prepared input\0" * 4097
        identity = self._identity(payload)
        with self._source(payload) as source_fd:
            with prepared_input.prepare_file_v1(source_fd, identity) as result:
                self.assertEqual(os.pread(result.firmware_fd, len(payload), 0), payload)
                self.assertEqual(fcntl.fcntl(result.firmware_fd, fcntl.F_GET_SEALS), SEALS)
                self.assertEqual(
                    fcntl.fcntl(result.firmware_fd, fcntl.F_GETFD), fcntl.FD_CLOEXEC,
                )
                record, encoded = self._read_record(result.record_fd)
                self.assertEqual(
                    set(record),
                    {
                        "schema", "resource_identity", "memfd_device", "memfd_inode",
                        "memfd_type", "memfd_size", "content_sha256", "seal_mask",
                        "identity",
                    },
                )
                self.assertEqual(record["resource_identity"], identity.encode())
                self.assertEqual(record["identity"], result.record_identity)
                without_identity = dict(record)
                del without_identity["identity"]
                canonical = json.dumps(
                    without_identity, sort_keys=True, separators=(",", ":"),
                ).encode("ascii") + b"\n"
                self.assertEqual(
                    result.record_identity,
                    hashlib.sha256(
                        b"Zero Sealed Execution Input Preparation v1\0" + canonical,
                    ).hexdigest(),
                )
                self.assertLessEqual(len(encoded), prepared_input.MAX_RECORD_BYTES)
                with self.assertRaises(PermissionError):
                    os.pwrite(result.firmware_fd, b"x", 0)
                with self.assertRaises(PermissionError):
                    os.ftruncate(result.firmware_fd, len(payload) + 1)

    def test_record_fd_is_sealed_readonly_and_has_no_write_capable_reference(self) -> None:
        with self._prepared(b"abc") as result:
            self.assertEqual(
                fcntl.fcntl(result.record_fd, fcntl.F_GETFL) & os.O_ACCMODE,
                os.O_RDONLY,
            )
            self.assertEqual(fcntl.fcntl(result.record_fd, fcntl.F_GET_SEALS), SEALS)
            self.assertEqual(fcntl.fcntl(result.record_fd, fcntl.F_GETFD), fcntl.FD_CLOEXEC)
            with self.assertRaises(OSError):
                os.write(result.record_fd, b"x")

    def test_receive_rejects_forged_identity_and_closes_both_fds(self) -> None:
        result = self._make_prepared(b"abc")
        firmware_fd, old_record_fd = result.take_fds()
        record, _ = self._read_record(old_record_fd)
        os.close(old_record_fd)
        record["identity"] = "0" * 64
        forged_record_fd = self._sealed_readonly_record(record)
        with self.assertRaisesRegex(prepared_input.PreparedInputError, "forged identity"):
            prepared_input.receive_prepared_input(
                firmware_fd,
                forged_record_fd,
                "0" * 64,
                self._identity(b"abc"),
            )
        self._assert_closed(firmware_fd)
        self._assert_closed(forged_record_fd)

    def test_receive_rejects_unknown_record_field(self) -> None:
        result = self._make_prepared(b"abc")
        firmware_fd, old_record_fd = result.take_fds()
        record, _ = self._read_record(old_record_fd)
        os.close(old_record_fd)
        record["ambient"] = "not allowed"
        record_fd = self._sealed_readonly_record(record)
        with self.assertRaisesRegex(prepared_input.PreparedInputError, "unknown or missing"):
            prepared_input.receive_prepared_input(
                firmware_fd,
                record_fd,
                result.record_identity,
                result.resource_identity,
            )
        self._assert_closed(firmware_fd)
        self._assert_closed(record_fd)

    def test_receive_rejects_resource_and_live_fd_mismatch(self) -> None:
        first = self._make_prepared(b"abc")
        second = self._make_prepared(b"xyz")
        first_firmware_fd, first_record_fd = first.take_fds()
        second_firmware_fd, second_record_fd = second.take_fds()
        try:
            with self.assertRaisesRegex(
                prepared_input.PreparedInputError, "expected ResourceIdentity",
            ):
                prepared_input.receive_prepared_input(
                    first_firmware_fd,
                    first_record_fd,
                    first.record_identity,
                    second.resource_identity,
                )
            self._assert_closed(first_firmware_fd)
            self._assert_closed(first_record_fd)

            third = self._make_prepared(b"xyz")
            third_firmware_fd, third_record_fd = third.take_fds()
            with self.assertRaisesRegex(
                prepared_input.PreparedInputError, "live firmware descriptor",
            ):
                prepared_input.receive_prepared_input(
                    third_firmware_fd,
                    self._duplicate(second_record_fd),
                    second.record_identity,
                    second.resource_identity,
                )
            self._assert_closed(third_firmware_fd)
            os.close(third_record_fd)
        finally:
            self._close_if_open(second_firmware_fd)
            self._close_if_open(second_record_fd)

    def test_pair_take_and_close_are_atomic(self) -> None:
        result = self._make_prepared(b"abc")
        firmware_fd, record_fd = result.take_fds()
        with self.assertRaisesRegex(prepared_input.PreparedInputError, "no longer owned"):
            _ = result.firmware_fd
        with self.assertRaisesRegex(prepared_input.PreparedInputError, "no longer owned"):
            _ = result.record_fd
        result.close()
        os.fstat(firmware_fd)
        os.fstat(record_fd)
        os.close(firmware_fd)
        os.close(record_fd)

        closed = self._make_prepared(b"xyz")
        closed_firmware_fd = closed.firmware_fd
        closed_record_fd = closed.record_fd
        closed.close()
        closed.close()
        self._assert_closed(closed_firmware_fd)
        self._assert_closed(closed_record_fd)

    def test_rejects_non_regular_and_write_capable_source(self) -> None:
        read_fd, write_fd = os.pipe()
        try:
            with self.assertRaisesRegex(prepared_input.PreparedInputError, "ordinary file"):
                prepared_input.prepare_file_v1(read_fd, self._identity(b"x"))
        finally:
            os.close(read_fd)
            os.close(write_fd)
        with tempfile.NamedTemporaryFile() as source:
            source.write(b"x")
            source.flush()
            with self.assertRaisesRegex(prepared_input.PreparedInputError, "read-only"):
                prepared_input.prepare_file_v1(source.fileno(), self._identity(b"x"))

    def test_rejects_size_and_hash_mismatch(self) -> None:
        with self._source(b"abc") as source_fd:
            with self.assertRaisesRegex(prepared_input.PreparedInputError, "size"):
                prepared_input.prepare_file_v1(
                    source_fd,
                    ResourceIdentity(hashlib.sha256(b"ab").hexdigest(), 2),
                )
        with self._source(b"abc") as source_fd:
            with self.assertRaisesRegex(prepared_input.PreparedInputError, "hash"):
                prepared_input.prepare_file_v1(
                    source_fd,
                    ResourceIdentity("0" * 64, 3),
                )

    def _make_prepared(self, payload: bytes) -> prepared_input.PreparedInput:
        with self._source(payload) as source_fd:
            return prepared_input.prepare_file_v1(source_fd, self._identity(payload))

    class _PreparedContext:
        def __init__(self, owner: PreparedInputTests, payload: bytes) -> None:
            self._result = owner._make_prepared(payload)

        def __enter__(self) -> prepared_input.PreparedInput:
            return self._result

        def __exit__(self, _type: object, _value: object, _traceback: object) -> None:
            self._result.close()

    def _prepared(self, payload: bytes) -> _PreparedContext:
        return self._PreparedContext(self, payload)

    @staticmethod
    def _identity(payload: bytes) -> ResourceIdentity:
        return ResourceIdentity(hashlib.sha256(payload).hexdigest(), len(payload))

    @staticmethod
    def _read_record(descriptor: int) -> tuple[dict[str, object], bytes]:
        encoded = os.pread(descriptor, os.fstat(descriptor).st_size, 0)
        return json.loads(encoded.decode("ascii")), encoded

    @staticmethod
    def _sealed_readonly_record(record: dict[str, object]) -> int:
        encoded = json.dumps(record, sort_keys=True, separators=(",", ":")).encode("ascii") + b"\n"
        writable = os.memfd_create("test-record", os.MFD_ALLOW_SEALING | os.MFD_CLOEXEC)
        os.write(writable, encoded)
        fcntl.fcntl(writable, fcntl.F_ADD_SEALS, SEALS)
        readonly = os.open(f"/proc/self/fd/{writable}", os.O_RDONLY | os.O_CLOEXEC)
        os.close(writable)
        return readonly

    @staticmethod
    def _duplicate(descriptor: int) -> int:
        duplicate = os.dup(descriptor)
        fcntl.fcntl(duplicate, fcntl.F_SETFD, fcntl.FD_CLOEXEC)
        return duplicate

    def _assert_closed(self, descriptor: int) -> None:
        with self.assertRaises(OSError):
            os.fstat(descriptor)

    @staticmethod
    def _close_if_open(descriptor: int) -> None:
        try:
            os.close(descriptor)
        except OSError:
            pass

    class _Source:
        def __init__(self, payload: bytes) -> None:
            self._temporary = tempfile.NamedTemporaryFile()
            self._temporary.write(payload)
            self._temporary.flush()
            self._fd = os.open(self._temporary.name, os.O_RDONLY | os.O_CLOEXEC)

        def __enter__(self) -> int:
            return self._fd

        def __exit__(self, _type: object, _value: object, _traceback: object) -> None:
            os.close(self._fd)
            self._temporary.close()

    def _source(self, payload: bytes) -> _Source:
        return self._Source(payload)


if __name__ == "__main__":
    unittest.main()
