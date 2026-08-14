from __future__ import annotations

import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from integration_oracle import OracleError, evaluate, evaluate_failure_text, evaluate_fatal, main


def serial(completion: str, extra: str = "") -> bytes:
    return (
        "[ 0.1] boot_dump.v1 guest.begin arch=x86_64\n"
        "[ 0.2] boot_dump.v1 guest.topology described_cpus=4 started_cpus=4\n"
        "[ 0.3] boot_dump.v1 guest.end\n"
        f"{extra}{completion}\n"
    ).encode()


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
                "inject": 0,
                "profile": "active",
                "qemu_smp": 4,
            }
            arguments.update(overrides)
            return evaluate(path, **arguments)

    def test_accepts_complete_pass(self) -> None:
        result = self.evaluate(serial(
            "test: complete iterations=3 executed=6 skipped=0 failures=0 pages=9/9 "
            "cooperative_tlb=1 seed=7 inject=0 PASS"
        ))
        self.assertEqual(result["executed"], 6)

    def test_rejects_metadata_mismatch(self) -> None:
        with self.assertRaises(OracleError):
            self.evaluate(serial(
                "test: complete iterations=3 executed=5 skipped=0 failures=0 pages=9/9 "
                "cooperative_tlb=1 seed=7 inject=0 PASS"
            ))

    def test_accepts_first_failure_completion(self) -> None:
        result = evaluate_failure_text(
            "test: complete iterations=3 executed=2 skipped=0 failures=1 pages=9/9 "
            "cooperative_tlb=1 seed=7 inject=0 FAIL\n",
        )
        self.assertEqual(result["failures"], 1)

    def test_oracle_error_completes_terminal_receipt(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            serial_path = root / "serial.log"
            terminal_path = root / "runner-terminal.txt"
            timeout_path = root / "timeout"
            serial_path.write_text("not a fatal dump\n", encoding="utf-8")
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

    def test_fatal_requires_one_owner_and_completion(self) -> None:
        panic = "panic: controlled probe"
        evaluate_fatal(
            "trigger\nzero.dump.envelope.v1 begin reason=panic build_id=test build_triple=test image_base=0\n"
            f"zero.dump.panic.v1 begin\n{panic}\nzero.dump.panic.v1 end\n"
            "zero.dump.stack.v1 begin status=ok\n"
            "zero.dump.stack.v1 end status=complete\n"
            "zero.dump.stop.v1 targets=0000000000000003 "
            "acknowledgements=0000000000000003 stop_available=0000000000000001 "
            "delivery_failed=0000000000000000 status=complete\n"
            "fatal-stop complete: all started remote CPUs acknowledged\n"
            "zero.dump.ring.v1 begin status=ok encoding=hex "
            "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
            "rotations=0000000000000000 available_bytes=0000000000000002 "
            "copied_bytes=0000000000000002\n6f6b\nzero.dump.ring.v1 end\n"
            "zero.dump.envelope.v1 end\n",
            7, "trigger", panic, True,
        )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                "trigger\nzero.dump.envelope.v1 begin reason=panic build_id=test build_triple=test image_base=0\n"
                f"zero.dump.panic.v1 begin\n{panic}\n{panic}\n"
                "zero.dump.panic.v1 end\n"
                "zero.dump.stack.v1 begin status=ok\n"
                "zero.dump.stack.v1 end status=complete\n"
                "zero.dump.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000003 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "fatal-stop complete: all started remote CPUs acknowledged\n"
                "zero.dump.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\n6f6b\nzero.dump.ring.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                7, "trigger", panic, True,
            )

    def test_fatal_rejects_inconsistent_stop_and_ring_records(self) -> None:
        panic = "panic: controlled probe"
        common = (
            "trigger\nzero.dump.envelope.v1 begin reason=panic build_id=test build_triple=test image_base=0\n"
            f"zero.dump.panic.v1 begin\n{panic}\nzero.dump.panic.v1 end\n"
            "zero.dump.stack.v1 begin status=ok\n"
            "zero.dump.stack.v1 end status=complete\n"
        )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                common
                + "zero.dump.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000002 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "fatal-stop complete: all started remote CPUs acknowledged\n"
                "zero.dump.ring.v1 begin status=ok encoding=hex "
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
                "fatal-stop complete: all started remote CPUs acknowledged\n"
                "zero.dump.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\nnot-hex\nzero.dump.ring.v1 end\n"
                "zero.dump.envelope.v1 end\n",
                7, "trigger", panic, True,
            )


if __name__ == "__main__":
    unittest.main()
