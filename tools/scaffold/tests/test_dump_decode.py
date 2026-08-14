from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from dump_decode import (
    DumpDecodeError, _resolve_symbols, decode_dump, dump_json_value, filter_dump,
    format_dump, format_symbols, verify_symbol_file,
)


def dump(ring: bytes = b"ok\n") -> bytes:
    encoded = ring.hex().encode()
    return (
        b"zero.dump.envelope.v1 begin reason=panic version_id=test build_triple=test image_base=0000000000000000 build_id=abcd\n"
        b"zero.dump.panic.v1 begin\n"
         b"kernel: example\n"
         b"caller=[<0000000000001000>] +0x0000000000000100\n"
        b"zero.dump.panic.v1 end\n"
        b"zero.dump.stack.v1 begin status=ok\n"
        b"zero.dump.stack.v1 frame=0000000000000000 address=0000000000002000 "
        b"image_offset=0000000000001000\n"
        b"zero.dump.stack.v1 end status=complete\n"
        b"zero.dump.stop.v1 targets=0000000000000003 acknowledgements=0000000000000003 "
        b"stop_available=0000000000000001 delivery_failed=0000000000000000 status=complete\n"
        b"zero.dump.ring.v1 begin status=ok encoding=hex "
        b"commit_sequence=0000000000000001 total_bytes=0000000000000002 "
        b"rotations=0000000000000000 available_bytes=0000000000000002 "
        + f"copied_bytes={len(ring):016x}".encode() + b"\n"
        + encoded + b"\nzero.dump.ring.v1 end\n"
        b"zero.dump.envelope.v1 end\n"
    )


class DumpDecodeTests(unittest.TestCase):
    def test_decodes_all_sections_and_ring_payload(self) -> None:
        parsed = decode_dump(dump())
        self.assertEqual(parsed["schema"], "zero.dump.v1")
        self.assertEqual(parsed["reason"], {
            "reason": "panic", "version_id": "test", "build_triple": "test",
            "build_id": "abcd",
            "image_base": "0000000000000000",
        })
        self.assertEqual(parsed["records"], [])
        sections = parsed["sections"]
        self.assertEqual(len(sections), 4)
        machine = dump_json_value(parsed)
        self.assertEqual(machine["stacktrace"], [{
            "depth": 0,
            "address": "0000000000002000",
            "image_offset": "0000000000001000",
        }])
        self.assertNotIn("frames", machine["sections"][1])
        ring = sections[-1]
        self.assertEqual(ring["schema"], "zero.dump.ring.v1")
        self.assertEqual(ring["payload"], b"ok\n")
        self.assertIn("decoded ring:", format_dump(parsed))
        json_ring = dump_json_value(parsed)["sections"][-1]
        self.assertEqual(json_ring["payload"]["encoding"], "bytes")
        self.assertEqual(json_ring["payload"]["hex"], "6f6b0a")
        self.assertNotIn("payload_hex", json_ring)
        self.assertNotIn("payload_text", json_ring)

    def test_decodes_pass_dump_with_generic_schema_namespace(self) -> None:
        parsed = decode_dump(dump().replace(
            b"reason=panic", b"reason=test-pass",
        ).replace(b"zero.dump.panic.v1", b"zero.dump.test.v1"))

        self.assertEqual(parsed["reason"]["reason"], "test-pass")
        self.assertEqual(parsed["sections"][0]["schema"], "zero.dump.test.v1")

    def test_human_and_json_share_decoded_ring_semantics(self) -> None:
        parsed = decode_dump(dump(b"ok\n"))
        human = format_dump(parsed)
        machine = dump_json_value(parsed)
        self.assertIn("ok", human)
        self.assertEqual(machine["sections"][-1]["payload"]["text"], "ok\n")

    def test_rejects_ring_payload_length_mismatch(self) -> None:
        malformed = dump().replace(b"copied_bytes=0000000000000003", b"copied_bytes=0000000000000004")
        with self.assertRaises(DumpDecodeError):
            decode_dump(malformed)

    def test_rejects_noncontiguous_stack_depth(self) -> None:
        malformed = dump().replace(
            b"frame=0000000000000000", b"frame=0000000000000001",
        )
        with self.assertRaisesRegex(DumpDecodeError, "depths are not contiguous"):
            decode_dump(malformed)

    def test_rejects_incomplete_envelope(self) -> None:
        with self.assertRaises(DumpDecodeError):
            decode_dump(dump().replace(b"zero.dump.envelope.v1 end\n", b""))

    def test_filters_sections_by_repeated_include_and_exclude_patterns(self) -> None:
        parsed = filter_dump(decode_dump(dump()), ["zero.dump.*"], ["zero.dump.ring.v1"])
        self.assertEqual(
            [section["schema"] for section in parsed["sections"]],
            ["zero.dump.panic.v1", "zero.dump.stack.v1", "zero.dump.stop.v1"],
        )

    def test_include_patterns_form_a_union(self) -> None:
        parsed = filter_dump(
            decode_dump(dump()), ["zero.dump.panic.v1", "zero.dump.ring.v1"], [],
        )
        self.assertEqual(
            [section["schema"] for section in parsed["sections"]],
            ["zero.dump.panic.v1", "zero.dump.ring.v1"],
        )

    def test_symbolization_deduplicates_and_adjusts_return_addresses(self) -> None:
        duplicate = dump().replace(
            b"image_offset=0000000000001000",
            b"image_offset=0000000000000100",
        )
        with tempfile.NamedTemporaryFile() as symbols:
            build_id = mock.Mock(returncode=0, stdout="Build ID: abcd\n")
            addr2line = mock.Mock(returncode=0, stdout="kernel_main_guarded\nmain.c:171\n")
            with mock.patch("dump_decode.subprocess.run", side_effect=(build_id, addr2line)) as run:
                symbols_file, resolved = _resolve_symbols(
                    decode_dump(duplicate), Path(symbols.name),
                )

        self.assertEqual(symbols_file, Path(symbols.name).resolve())
        self.assertEqual(resolved, {"100": "kernel_main_guarded (main.c:171)"})
        self.assertEqual(run.call_args_list[1].kwargs["input"], "0xff\n")

    def test_symbolized_caller_is_visible_without_stacktrace(self) -> None:
        parsed = filter_dump(decode_dump(dump()), ["zero.dump.panic.v1"], [])
        output = format_symbols(
            parsed, Path("libzero.so"), {"100": "kernel_main_guarded (main.c:171)"},
        )

        self.assertIn("Caller:\n  +0x100: kernel_main_guarded (main.c:171)", output)
        self.assertNotIn("Stacktrace", output)

    def test_json_stacktrace_includes_symbol_on_each_frame(self) -> None:
        parsed = decode_dump(dump())
        parsed["symbols"] = {"1000": "kernel_main_guarded (main.c:171)"}

        self.assertEqual(
            dump_json_value(parsed)["stacktrace"][0]["symbol"],
            "kernel_main_guarded (main.c:171)",
        )

    def test_rejects_mismatched_symbol_build_id(self) -> None:
        with tempfile.NamedTemporaryFile() as symbols, \
                mock.patch("dump_decode.subprocess.run", return_value=mock.Mock(
                    returncode=0, stdout="Build ID: beef\n",
                )):
            with self.assertRaisesRegex(DumpDecodeError, "build-id mismatch"):
                verify_symbol_file(decode_dump(dump()), Path(symbols.name))


if __name__ == "__main__":
    unittest.main()
