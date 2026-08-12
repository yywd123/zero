from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from log_decode import LogDecodeError, decode_dump, dump_json_value, format_dump


def dump(ring: bytes = b"ok\n") -> bytes:
    encoded = ring.hex().encode()
    return (
        b"zero.fatal.envelope.v1 begin reason=panic\n"
        b"zero.fatal.panic.v1 begin\n"
        b"panic: example caller=[<0000000000001000>] +0x0000000000000100\n"
        b"zero.fatal.panic.v1 end\n"
        b"zero.fatal.stack.v1 begin status=ok\n"
        b"zero.fatal.stack.v1 frame=0000000000000000 address=0000000000002000 "
        b"image_offset=0000000000001000\n"
        b"zero.fatal.stack.v1 end status=complete\n"
        b"zero.fatal.stop.v1 targets=0000000000000003 acknowledgements=0000000000000003 "
        b"stop_available=0000000000000001 delivery_failed=0000000000000000 status=complete\n"
        b"zero.fatal.ring.v1 begin status=ok encoding=hex "
        b"commit_sequence=0000000000000001 total_bytes=0000000000000002 "
        b"rotations=0000000000000000 available_bytes=0000000000000002 "
        + f"copied_bytes={len(ring):016x}".encode() + b"\n"
        + encoded + b"\nzero.fatal.ring.v1 end\n"
        b"zero.fatal.envelope.v1 end\n"
    )


class LogDecodeTests(unittest.TestCase):
    def test_decodes_all_sections_and_ring_payload(self) -> None:
        parsed = decode_dump(dump())
        self.assertEqual(parsed["reason"], {"reason": "panic"})
        sections = parsed["sections"]
        self.assertEqual(len(sections), 4)
        ring = sections[-1]
        self.assertEqual(ring["schema"], "zero.fatal.ring.v1")
        self.assertEqual(ring["payload"], b"ok\n")
        self.assertIn("decoded ring:", format_dump(parsed))
        self.assertNotIn("payload", dump_json_value(parsed)["sections"][-1])
        self.assertEqual(dump_json_value(parsed)["sections"][-1]["payload_hex"], "6f6b0a")

    def test_rejects_ring_payload_length_mismatch(self) -> None:
        malformed = dump().replace(b"copied_bytes=0000000000000003", b"copied_bytes=0000000000000004")
        with self.assertRaises(LogDecodeError):
            decode_dump(malformed)

    def test_rejects_incomplete_envelope(self) -> None:
        with self.assertRaises(LogDecodeError):
            decode_dump(dump().replace(b"zero.fatal.envelope.v1 end\n", b""))


if __name__ == "__main__":
    unittest.main()
