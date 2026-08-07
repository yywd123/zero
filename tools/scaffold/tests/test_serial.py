from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from serial import SerialParser, classify_debug_exit, parse_bytes


class SerialParserTests(unittest.TestCase):
    def test_complete_record_across_chunks_and_crlf(self) -> None:
        parser = SerialParser()
        parser.feed(b"[ 1.00] test: com")
        parser.feed(b"plete iterations=1 executed=54 skipped=0 failures=0 ")
        parser.feed(b"pages=137/137 cooperative_tlb=1 seed=1 inject=0 PASS\r\n")
        result = parser.finish()
        self.assertEqual(result["completion_count"], 1)
        self.assertEqual(result["terminal_count"], 1)

    def test_panic_caller_and_fatal_rip(self) -> None:
        result = parse_bytes(
            b"panic: broken caller=[<ffff800000001234>] +0x1234\n"
            b"fatal-kernel: cpu=2 rip=ffff800000004321\n"
        )
        self.assertEqual(result["panic_callers"][0]["offset"], "1234")
        self.assertEqual(result["fatal_rips"], ["ffff800000004321"])

    def test_fail_skip_interleaving_and_duplicate_terminal(self) -> None:
        result = parse_bytes(
            b"[ 1.00]   [SKIP] iter=0 test=a\n"
            b"[ 1.01]   [FAIL] iter=0 test=b\n"
            b"test: complete one PASS\n"
            b"[ 1.02] test: complete two PASS\n"
        )
        self.assertEqual(result["terminal_count"], 2)
        self.assertEqual([finding["kind"] for finding in result["findings"]], ["test-skip", "test-failure"])
        self.assertEqual(result["findings"][1]["source"], "serial")
        self.assertGreater(result["findings"][1]["serial_offset"], 0)

    def test_zero_terminal_and_truncated_tail(self) -> None:
        result = parse_bytes(b"panic: truncated")
        self.assertEqual(result["terminal_count"], 0)
        self.assertFalse(result["tail_complete"])

    def test_debug_exit_classification_is_external(self) -> None:
        self.assertEqual(classify_debug_exit(1), "PASS")
        self.assertEqual(classify_debug_exit(3), "FAIL")
        self.assertEqual(classify_debug_exit(7), "PANIC")
        self.assertEqual(classify_debug_exit(9), "UNKNOWN")


if __name__ == "__main__":
    unittest.main()
