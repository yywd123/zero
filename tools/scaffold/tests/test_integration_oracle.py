from __future__ import annotations

import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from integration_oracle import (
    OracleError, evaluate, evaluate_failure_text, evaluate_fatal,
    evaluate_fatal_uart_busy, main,
)
from tools.scaffold.tests.test_dump_decode import build_dump, catalog_messages_dump


def _u64(value: int) -> bytes:
    return value.to_bytes(8, "little")


def _cpu_record(apic_id: int, cpu_flags: int, source: int) -> bytes:
    payload = apic_id.to_bytes(4, "little") + bytes((2, cpu_flags, source))
    if source == 3:
        payload += bytes((0x26, 0)) + _u64(0)
        gprs = [0] * 15
        gprs[6] = 0x2000
        values = gprs + [0x1000, 0, 0, 0x3000, 0, 0, 0x4000]
    else:
        payload += bytes((0xad, 2)) + _u64(0)
        values = [0] * 15 + [0x5000, 8, 0x202, 0x6000, 0, 0, 0x4000]
    return payload + b"".join(_u64(value) for value in values)


_CPU_PAYLOAD = b"".join((
    _cpu_record(0, 0x09, 3),
    _cpu_record(1, 0x07, 1),
    _cpu_record(2, 0x07, 1),
    _cpu_record(3, 0x07, 1),
))


FATAL_CAPTURE = (
    "zero.dump.capture.v1 status=complete ready_cpus=0000000000000004 "
    "committed_cpus=0000000000000004 targeted_cpus=0000000000000003 "
    "targeted_committed=0000000000000003 local_status=committed "
    "local_source=0000000000000003 local_vector=0000000000000000 "
    "local_rip=0000000000001000\n"
    "zero.dump.cpus.v1 begin status=complete encoding=hex total_cpus=0000000000000004 "
    "serialized_cpus=0000000000000004 "
    f"payload_bytes={len(_CPU_PAYLOAD):016x}\n"
    f"{_CPU_PAYLOAD.hex()}\n"
    "zero.dump.cpus.v1 end\n"
)
FATAL_STACK = (
    "zero.dump.stack.v1 begin status=ok\n"
    "zero.dump.stack.v1 end status=complete\n"
)
FATAL_BOOT = (
    "zero.dump.boot.v1 status=available source=rdseed "
    "nonce=00112233445566778899aabbccddeeff\n"
)


def serial(completion: str, extra: str = "") -> bytes:
    ring = f"{extra}{completion}\n".encode()
    message_dump = catalog_messages_dump([
        (0x101, (4, 4, 0, 0)),
        (0x10c, (1, 1, 4, 1)),
    ])
    begin = message_dump.index(b"zero.dump.messages.v1 begin")
    end_marker = b"zero.dump.messages.v1 end\n"
    end = message_dump.index(end_marker, begin) + len(end_marker)
    return build_dump("pass", ring).replace(
        b"zero.dump.envelope.v1 end\n",
        message_dump[begin:end] + b"zero.dump.envelope.v1 end\n",
    )


class IntegrationOracleTests(unittest.TestCase):
    def evaluate(self, data: bytes, **overrides: object) -> dict[str, int | str]:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            path.write_bytes(data)
            arguments = {
                "qemu_status": 1,
                "expected_test_count": 2,
                "iterations": 3,
                "seed": 7,
                "inject": (),
                "profile": "active",
                "qemu_smp": 4,
            }
            arguments.update(overrides)
            return evaluate(path, **arguments)

    def test_accepts_complete_pass(self) -> None:
        result = self.evaluate(serial(
            "test: complete iterations=3 executed=6 skipped=0 failures=0 pages=9/9 "
            "cooperative_tlb=1 seed=7 inject=[] PASS"
        ))
        self.assertEqual(result["executed"], 6)

    def test_rejects_metadata_mismatch(self) -> None:
        with self.assertRaises(OracleError):
            self.evaluate(serial(
                "test: complete iterations=3 executed=5 skipped=0 failures=0 pages=9/9 "
                "cooperative_tlb=1 seed=7 inject=[] PASS"
            ))

    def test_compares_exact_named_injection_selection(self) -> None:
        completion = serial(
            "test: complete iterations=3 executed=6 skipped=0 failures=0 pages=9/9 "
            "cooperative_tlb=1 seed=7 inject=[sched-commit,boundary] PASS"
        )
        self.evaluate(completion, inject=("sched-commit", "boundary"))
        for selection in (("boundary", "sched-commit"), ("sched-commit",), ()):
            with self.subTest(selection=selection), self.assertRaises(OracleError):
                self.evaluate(completion, inject=selection)

    def test_rejects_non_array_completion_injection(self) -> None:
        with self.assertRaises(OracleError):
            self.evaluate(serial(
                "test: complete iterations=3 executed=6 skipped=0 failures=0 pages=9/9 "
                "cooperative_tlb=1 seed=7 inject=5 PASS"
            ))

    def test_accepts_first_failure_completion(self) -> None:
        result = evaluate_failure_text(
            "test: complete iterations=3 executed=2 skipped=0 failures=1 pages=9/9 "
            "cooperative_tlb=1 seed=7 inject=[] FAIL\n",
        )
        self.assertEqual(result["failures"], 1)

    def test_oracle_error_completes_terminal_receipt(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial_path = root / "serial.log"
            terminal_path = root / "runner-terminal.txt"
            timeout_path = root / "timeout"
            serial_path.write_text("not a terminal dump\n", encoding="utf-8")
            terminal_path.write_text("qemu_status=7\n", encoding="ascii")
            with mock.patch("integration_oracle.wait_for_stable"):
                status = main([
                    "--serial", str(serial_path), "--terminal", str(terminal_path),
                    "--timeout-marker", str(timeout_path), "--qemu-status", "7",
                    "--expected-test-count", "1", "--qemu-smp", "1",
                    "--timeout-seconds", "1",
                ])
            self.assertEqual(status, 1)
            self.assertEqual(terminal_path.read_text(encoding="ascii").splitlines(), [
                "qemu_status=7", "exit_reason=oracle-error", "runner_exit_status=1",
            ])

    def test_fatal_uart_busy_requires_bounded_no_pass_evidence(self) -> None:
        evaluate_fatal_uart_busy("", 9, ("fatal-uart-busy",))
        for text, status, injections in (
            ("", 7, ("fatal-uart-busy",)),
            ("", 9, ("fatal-uart-busy", "fatal-stop")),
            ("zero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest\nzero.dump.envelope.v1 end\n",
             9, ("fatal-uart-busy",)),
            ("test: complete iterations=1 executed=1 skipped=0 failures=0 PASS\n",
             9, ("fatal-uart-busy",)),
            ("test: complete iterations=1 executed=1 skipped=0 failures=0 PASS\r\n",
             9, ("fatal-uart-busy",)),
        ):
            with self.assertRaises(OracleError):
                evaluate_fatal_uart_busy(text, status, injections)

    def test_timeout_writes_one_terminal_reason(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial_path = root / "serial.log"
            terminal_path = root / "runner-terminal.txt"
            timeout_path = root / "timeout"
            serial_path.write_bytes(b"")
            terminal_path.write_text("qemu_status=0\n", encoding="ascii")
            timeout_path.touch()
            with mock.patch("integration_oracle.wait_for_stable"):
                status = main([
                    "--serial", str(serial_path), "--terminal", str(terminal_path),
                    "--timeout-marker", str(timeout_path), "--qemu-status", "0",
                    "--expected-test-count", "1", "--qemu-smp", "1",
                    "--timeout-seconds", "1",
                ])
            self.assertEqual(status, 1)
            self.assertEqual(terminal_path.read_text(encoding="ascii").splitlines(), [
                "qemu_status=0", "exit_reason=timeout", "runner_exit_status=1",
            ])

    def test_complete_envelope_is_not_hidden_by_later_partial_begin(self) -> None:
        with self.assertRaises(OracleError):
            evaluate_fatal_uart_busy(
                "zero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest\n"
                "zero.dump.envelope.v1 end\n"
                "zero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest\n",
                9, ("fatal-uart-busy",))

    def test_fatal_uart_busy_main_writes_typed_receipt(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial_path = root / "serial.log"
            terminal_path = root / "runner-terminal.txt"
            timeout_path = root / "timeout"
            serial_path.write_bytes(b"")
            terminal_path.write_text("qemu_status=9\n", encoding="ascii")
            environment = {
                "ZERO_QEMU_EXPECT_FATAL_UART_BUSY": "1",
                "ZERO_TEST_INJECT": "fatal-uart-busy",
            }
            with mock.patch.dict("os.environ", environment, clear=False), \
                    mock.patch("integration_oracle.wait_for_stable"):
                status = main([
                    "--serial", str(serial_path), "--terminal", str(terminal_path),
                    "--timeout-marker", str(timeout_path), "--qemu-status", "9",
                    "--expected-test-count", "1", "--qemu-smp", "4",
                    "--timeout-seconds", "30",
                ])
            self.assertEqual(status, 0)
            receipt = terminal_path.read_text(encoding="ascii")
            self.assertIn("transport_outcome=poll-budget-exhausted\n", receipt)
            self.assertIn("diagnostic_verdict=no-pass\n", receipt)
            self.assertIn("exit_reason=uart-failure-bounded\n", receipt)
            self.assertIn("runner_exit_status=0\n", receipt)

    def test_fatal_requires_one_owner_and_completion(self) -> None:
        panic = "panic: controlled probe"
        evaluate_fatal(
            "trigger\nzero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest build_id=test build_triple=test image_base=0\n"
            + FATAL_BOOT
            + f"zero.dump.panic.v1 begin\n{panic}\nzero.dump.panic.v1 end\n"
            "zero.dump.stop.v1 targets=0000000000000003 "
            "acknowledgements=0000000000000003 stop_available=0000000000000001 "
            "delivery_failed=0000000000000000 status=complete\n"
            "terminal-stop complete: all started remote CPUs acknowledged\n"
            + FATAL_CAPTURE
            + FATAL_STACK
            + "zero.dump.ring.v1 begin status=ok encoding=hex "
            "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
            "rotations=0000000000000000 available_bytes=0000000000000002 "
            "copied_bytes=0000000000000002\n6f6b\nzero.dump.ring.v1 end\n"
            "zero.dump.envelope.v1 end\n",
            7, "trigger", panic, True,
        )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                "trigger\nzero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest build_id=test build_triple=test image_base=0\n"
                + FATAL_BOOT
                + f"zero.dump.panic.v1 begin\n{panic}\n{panic}\n"
                "zero.dump.panic.v1 end\n"
                "zero.dump.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000003 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "terminal-stop complete: all started remote CPUs acknowledged\n"
                + FATAL_CAPTURE
                + FATAL_STACK
                + "zero.dump.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\n6f6b\nzero.dump.ring.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                7, "trigger", panic, True,
            )

    def test_fatal_rejects_inconsistent_stop_and_ring_records(self) -> None:
        panic = "panic: controlled probe"
        common = (
            "trigger\nzero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest build_id=test build_triple=test image_base=0\n"
            + FATAL_BOOT
            + f"zero.dump.panic.v1 begin\n{panic}\nzero.dump.panic.v1 end\n"
        )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                common
                + "zero.dump.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000002 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "terminal-stop complete: all started remote CPUs acknowledged\n"
                + FATAL_CAPTURE
                + FATAL_STACK
                + "zero.dump.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\n6f6b\nzero.dump.ring.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                7, "trigger", panic, True,
            )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                common
                + "zero.dump.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000003 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "terminal-stop complete: all started remote CPUs acknowledged\n"
                + FATAL_CAPTURE
                + FATAL_STACK
                + "zero.dump.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\nnot-hex\nzero.dump.ring.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                7, "trigger", panic, True,
            )

    def test_fatal_rejects_non_panic_local_capture(self) -> None:
        panic = "panic: controlled probe"
        text = (
            "trigger\nzero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest build_id=test build_triple=test image_base=0\n"
            + FATAL_BOOT
            + f"zero.dump.panic.v1 begin\n{panic}\nzero.dump.panic.v1 end\n"
            "zero.dump.stop.v1 targets=0000000000000003 "
            "acknowledgements=0000000000000003 stop_available=0000000000000001 "
            "delivery_failed=0000000000000000 status=complete\n"
            "terminal-stop complete: all started remote CPUs acknowledged\n"
            + FATAL_CAPTURE.replace(
                "local_source=0000000000000003",
                "local_source=0000000000000001",
            )
            + FATAL_STACK
            + "zero.dump.ring.v1 begin status=ok encoding=hex "
            "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
            "rotations=0000000000000000 available_bytes=0000000000000002 "
            "copied_bytes=0000000000000002\n6f6b\nzero.dump.ring.v1 end\n"
            "zero.dump.envelope.v1 end\n"
        )
        with self.assertRaisesRegex(OracleError, "fatal capture is incomplete"):
            evaluate_fatal(text, 7, "trigger", panic, True)

    def test_fatal_allows_missing_ack_when_policy_is_relaxed(self) -> None:
        panic = "panic: controlled probe"
        payload = bytearray(_CPU_PAYLOAD)
        payload[3 * 193 + 5] &= ~0x04
        capture = FATAL_CAPTURE.replace(_CPU_PAYLOAD.hex(), payload.hex())
        text = (
            "trigger\nzero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest build_id=test build_triple=test image_base=0\n"
            + FATAL_BOOT
            + f"zero.dump.panic.v1 begin\n{panic}\nzero.dump.panic.v1 end\n"
            "zero.dump.stop.v1 targets=0000000000000003 "
            "acknowledgements=0000000000000002 stop_available=0000000000000001 "
            "delivery_failed=0000000000000000 status=incomplete\n"
            "terminal-stop incomplete: one or more CPUs did not enter NMI stop\n"
            + capture + FATAL_STACK
            + "zero.dump.ring.v1 begin status=ok encoding=hex "
            "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
            "rotations=0000000000000000 available_bytes=0000000000000002 "
            "copied_bytes=0000000000000002\n6f6b\nzero.dump.ring.v1 end\n"
            "zero.dump.envelope.v1 end\n"
        )
        evaluate_fatal(text, 7, "trigger", panic, False)


if __name__ == "__main__":
    unittest.main()
