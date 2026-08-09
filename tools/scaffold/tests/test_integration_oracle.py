from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from integration_oracle import OracleError, evaluate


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


if __name__ == "__main__":
    unittest.main()
