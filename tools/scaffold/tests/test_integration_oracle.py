from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from integration_oracle import OracleError, evaluate, evaluate_fatal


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
        ), require_no_skips=True, require_complete_topology=True)
        self.assertEqual(result["executed"], 6)

    def test_rejects_metadata_mismatch(self) -> None:
        with self.assertRaises(OracleError):
            self.evaluate(serial(
                "test: complete iterations=3 executed=5 skipped=0 failures=0 pages=9/9 "
                "cooperative_tlb=1 seed=7 inject=0 PASS"
            ))

    def test_requires_configured_marker(self) -> None:
        with self.assertRaises(OracleError):
            self.evaluate(serial(
                "test: complete iterations=3 executed=6 skipped=0 failures=0 pages=9/9 "
                "cooperative_tlb=1 seed=7 inject=0 PASS"
            ), required_log="required marker")

    def test_fatal_requires_one_owner_and_completion(self) -> None:
        panic = "panic: controlled probe"
        evaluate_fatal(
            "trigger\nzero.fatal.envelope.v1 begin reason=panic\n"
            f"zero.fatal.panic.v1 begin\n{panic}\nzero.fatal.panic.v1 end\n"
            "zero.fatal.stack.v1 begin status=ok\n"
            "zero.fatal.stack.v1 end status=complete\n"
            "zero.fatal.stop.v1 targets=0000000000000003 "
            "acknowledgements=0000000000000003 stop_available=0000000000000001 "
            "delivery_failed=0000000000000000 status=complete\n"
            "fatal-stop complete: all started remote CPUs acknowledged\n"
            "zero.fatal.ring.v1 begin status=ok encoding=hex "
            "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
            "rotations=0000000000000000 available_bytes=0000000000000002 "
            "copied_bytes=0000000000000002\n6f6b\nzero.fatal.ring.v1 end\n"
            "zero.fatal.envelope.v1 end\n",
            7, "trigger", panic, True,
        )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                "trigger\nzero.fatal.envelope.v1 begin reason=panic\n"
                f"zero.fatal.panic.v1 begin\n{panic}\n{panic}\n"
                "zero.fatal.panic.v1 end\n"
                "zero.fatal.stack.v1 begin status=ok\n"
                "zero.fatal.stack.v1 end status=complete\n"
                "zero.fatal.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000003 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "fatal-stop complete: all started remote CPUs acknowledged\n"
                "zero.fatal.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\n6f6b\nzero.fatal.ring.v1 end\n"
                "zero.fatal.envelope.v1 end\n",
                7, "trigger", panic, True,
            )

    def test_fatal_rejects_inconsistent_stop_and_ring_records(self) -> None:
        panic = "panic: controlled probe"
        common = (
            "trigger\nzero.fatal.envelope.v1 begin reason=panic\n"
            f"zero.fatal.panic.v1 begin\n{panic}\nzero.fatal.panic.v1 end\n"
            "zero.fatal.stack.v1 begin status=ok\n"
            "zero.fatal.stack.v1 end status=complete\n"
        )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                common
                + "zero.fatal.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000002 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "fatal-stop complete: all started remote CPUs acknowledged\n"
                "zero.fatal.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\n6f6b\nzero.fatal.ring.v1 end\n"
                "zero.fatal.envelope.v1 end\n",
                7, "trigger", panic, True,
            )
        with self.assertRaises(OracleError):
            evaluate_fatal(
                common
                + "zero.fatal.stop.v1 targets=0000000000000003 "
                "acknowledgements=0000000000000003 stop_available=0000000000000001 "
                "delivery_failed=0000000000000000 status=complete\n"
                "fatal-stop complete: all started remote CPUs acknowledged\n"
                "zero.fatal.ring.v1 begin status=ok encoding=hex "
                "commit_sequence=0000000000000001 total_bytes=0000000000000002 "
                "rotations=0000000000000000 available_bytes=0000000000000002 "
                "copied_bytes=0000000000000002\nnot-hex\nzero.fatal.ring.v1 end\n"
                "zero.fatal.envelope.v1 end\n",
                7, "trigger", panic, True,
            )


if __name__ == "__main__":
    unittest.main()
