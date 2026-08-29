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
        b"zero.dump.envelope.v1 begin kind=fatal reason=panic trigger=guest version_id=test build_triple=test image_base=0000000000000000 build_id=abcd\n"
        b"zero.dump.boot.v1 status=available source=rdseed nonce=00112233445566778899aabbccddeeff\n"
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
        b"zero.dump.capture.v1 status=complete ready_cpus=0000000000000001 "
        b"committed_cpus=0000000000000001 targeted_cpus=0000000000000000 "
        b"targeted_committed=0000000000000000 local_status=committed "
        b"local_source=0000000000000003 local_vector=0000000000000000 "
        b"local_rip=0000000000001000\n"
        b"zero.dump.ring.v1 begin status=ok encoding=hex "
        b"commit_sequence=0000000000000001 total_bytes=0000000000000002 "
        b"rotations=0000000000000000 available_bytes=0000000000000002 "
        + f"copied_bytes={len(ring):016x}".encode() + b"\n"
        + encoded + b"\nzero.dump.ring.v1 end\n"
        b"zero.dump.envelope.v1 end\n"
    )


def _u64(value: int) -> bytes:
    return value.to_bytes(8, "little")


def cpus_dump() -> bytes:
    gprs = [0] * 15
    gprs[6] = 0x2000
    values = gprs + [0x1000, 0, 0, 0x3000, 0, 0, 0x4000]
    payload = (
        (0).to_bytes(4, "little") + bytes((2, 0x09, 3, 0x26, 0))
        + _u64(0) + b"".join(_u64(value) for value in values)
    )
    section = (
        b"zero.dump.cpus.v1 begin status=complete encoding=hex "
        b"total_cpus=0000000000000001 serialized_cpus=0000000000000001 "
        + f"payload_bytes={len(payload):016x}\n".encode()
        + payload.hex().encode() + b"\nzero.dump.cpus.v1 end\n"
    )
    return dump().replace(
        b"targets=0000000000000003 acknowledgements=0000000000000003",
        b"targets=0000000000000000 acknowledgements=0000000000000000",
    ).replace(
        b"zero.dump.ring.v1 begin", section + b"zero.dump.ring.v1 begin",
    )


def _mix_integrity(value: int, field: int) -> int:
    return ((value ^ (field & 0xffffffffffffffff)) * 1099511628211) & 0xffffffffffffffff


def sidecar_dump() -> bytes:
    values = (1, 7, -7, 3, 1, 2, 3, 4)
    integrity = 1469598103934665603
    for value in values:
        integrity = _mix_integrity(integrity, value)
    section = (
        b"zero.dump.sidecar.v1 begin status=ok first_sequence=0000000000000001 "
        b"next_sequence=0000000000000001 copied_records=0000000000000001 "
        b"missing_records=0000000000000000 dropped_records=0000000000000000 "
        b"truncated=0000000000000000\n"
        b"zero.dump.sidecar.v1 sequence=0000000000000001 event=0000000000000007 "
        b"status=00000000fffffff9 flags=0000000000000003 arg0=0000000000000001 "
        b"arg1=0000000000000002 arg2=0000000000000003 "
        b"arg3=0000000000000004 "
        + f"integrity={integrity:016x}\n".encode()
        + b"zero.dump.sidecar.v1 end\n"
    )
    return dump().replace(b"zero.dump.envelope.v1 end\n", section + b"zero.dump.envelope.v1 end\n")


def messages_dump() -> bytes:
    values = (1, 0x100, 1, 0, 10, 4096, 48, 0)
    integrity = 1469598103934665603
    for value in values:
        integrity = _mix_integrity(integrity, value)
    section = (
        b"zero.dump.messages.v1 begin status=ok capacity=0000000000000080 "
        b"first_available_sequence=0000000000000001 first_sequence=0000000000000001 "
        b"next_sequence=0000000000000001 copied_records=0000000000000001 "
        b"missing_records=0000000000000000 dropped_records=0000000000000000 "
        b"overwritten_records=0000000000000000 truncated=0000000000000000\n"
        b"zero.dump.messages.v1 sequence=0000000000000001 message=0000000000000100 "
        b"source=0000000000000001 flags=0000000000000000 arg0=000000000000000a "
        b"arg1=0000000000001000 arg2=0000000000000030 arg3=0000000000000000 "
        + f"integrity={integrity:016x}\n".encode()
        + b"zero.dump.messages.v1 end\n"
    )
    return dump().replace(
        b"zero.dump.envelope.v1 end\n", section + b"zero.dump.envelope.v1 end\n",
    )


def catalog_messages_dump(records: list[tuple[int, tuple[int, int, int, int]]]) -> bytes:
    lines: list[bytes] = []
    for sequence, (message, arguments) in enumerate(records, 1):
        values = (sequence, message, 1, 0, *arguments)
        integrity = 1469598103934665603
        for value in values:
            integrity = _mix_integrity(integrity, value)
        lines.append(
            f"zero.dump.messages.v1 sequence={sequence:016x} message={message:016x} "
            f"source={1:016x} flags={0:016x} arg0={arguments[0]:016x} "
            f"arg1={arguments[1]:016x} arg2={arguments[2]:016x} "
            f"arg3={arguments[3]:016x} integrity={integrity:016x}\n".encode()
        )
    count = len(records)
    section = (
        b"zero.dump.messages.v1 begin status=ok capacity=0000000000000080 "
        + f"first_available_sequence={1 if count else 0:016x} ".encode()
        + f"first_sequence={1 if count else 0:016x} next_sequence={count:016x} ".encode()
        + f"copied_records={count:016x} ".encode()
        + b"missing_records=0000000000000000 dropped_records=0000000000000000 "
        b"overwritten_records=0000000000000000 truncated=0000000000000000\n"
        + b"".join(lines) + b"zero.dump.messages.v1 end\n"
    )
    return dump().replace(
        b"zero.dump.envelope.v1 end\n", section + b"zero.dump.envelope.v1 end\n",
    )


def production_dump(profile: bytes = b"generic", device_profile: bytes = b"none") -> bytes:
    ring = b"[0.000] zero: production lifecycle verified\n[0.000] zero: production init ready\n"
    return (
        b"zero.dump.envelope.v1 begin kind=completion reason=production-acceptance trigger=guest version_id=test "
        b"build_triple=test image_base=0000000000000000 build_id=abcd\n"
        b"zero.dump.boot.v1 status=available source=rdseed "
        b"nonce=00112233445566778899aabbccddeeff\n"
        b"zero.dump.production.v1 begin\n"
        b"personality=acceptance-completion profile=" + profile
        + b" device_profile=" + device_profile
        + b" assertion=ready authority=committed status=pass\n"
        b"zero.dump.production.v1 end\n"
        b"zero.dump.stop.v1 targets=0000000000000000 acknowledgements=0000000000000000 "
        b"stop_available=0000000000000001 delivery_failed=0000000000000000 status=complete\n"
        b"zero.dump.ring.v1 begin status=ok encoding=hex "
        b"commit_sequence=0000000000000001 total_bytes=" + f"{len(ring):016x}".encode()
        + b" rotations=0000000000000000 available_bytes=" + f"{len(ring):016x}".encode()
        + b" copied_bytes=" + f"{len(ring):016x}".encode() + b"\n"
        + ring.hex().encode() + b"\nzero.dump.ring.v1 end\n"
        b"zero.dump.envelope.v1 end\n"
    )


def test_dump(result: str, ring: bytes = b"ok\n") -> bytes:
    reason = "test-pass" if result == "pass" else "test-fail"
    primary = (
        b"zero.dump.test.v1 begin\n"
        + f"test_result={result}\n".encode()
        + b"zero.dump.test.v1 end"
    )
    return dump(ring).replace(
        b"kind=fatal reason=panic trigger=guest",
        f"kind=completion reason={reason} trigger=guest".encode(), 1,
    ).replace(
        b"zero.dump.panic.v1 begin\n"
        b"kernel: example\n"
        b"caller=[<0000000000001000>] +0x0000000000000100\n"
        b"zero.dump.panic.v1 end",
        primary, 1,
    )


def diagnostic_dump() -> bytes:
    ring = b""
    return (
        b"zero.dump.envelope.v1 begin kind=diagnostic reason=nmi-snapshot "
        b"entry=architectural-nmi origin=unknown version_id=test "
        b"build_triple=test image_base=0000000000000000 build_id=abcd\n"
        b"zero.dump.boot.v1 status=available source=rdseed "
        b"nonce=00112233445566778899aabbccddeeff\n"
        b"zero.dump.diagnostic.v1 begin\n"
        b"entry=architectural-nmi origin=unknown source=ist "
        b"vector=0000000000000002 rip=0000000000003000 cs=0000000000000008 "
        b"rflags=0000000000000202 rsp=0000000000004000\n"
        b"zero.dump.diagnostic.v1 end\n"
        b"zero.dump.stop.v1 targets=0000000000000003 acknowledgements=0000000000000003 "
        b"stop_available=0000000000000001 delivery_failed=0000000000000000 status=complete\n"
        b"zero.dump.capture.v1 status=complete ready_cpus=0000000000000004 "
        b"committed_cpus=0000000000000004 targeted_cpus=0000000000000003 "
        b"targeted_committed=0000000000000003 local_status=committed "
        b"local_source=0000000000000001 local_vector=0000000000000002 "
        b"local_rip=0000000000003000\n"
        b"zero.dump.ring.v1 begin status=ok encoding=hex "
        b"commit_sequence=0000000000000001 total_bytes=0000000000000000 "
        b"rotations=0000000000000000 available_bytes=0000000000000000 "
        b"copied_bytes=0000000000000000\n"
        b"\nzero.dump.ring.v1 end\n"
        b"zero.dump.envelope.v1 end\n"
    )


class DumpDecodeTests(unittest.TestCase):
    def test_decodes_all_sections_and_ring_payload(self) -> None:
        parsed = decode_dump(dump())
        self.assertEqual(parsed["schema"], "zero.dump.v1")
        self.assertEqual(parsed["envelope"], {
            "kind": "fatal", "reason": "panic", "trigger": "guest",
            "version_id": "test", "build_triple": "test",
            "build_id": "abcd",
            "image_base": "0000000000000000",
        })
        self.assertEqual(parsed["records"], [])
        sections = parsed["sections"]
        self.assertEqual(len(sections), 6)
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
        parsed = decode_dump(test_dump("pass"))

        self.assertEqual(parsed["envelope"]["reason"], "test-pass")
        self.assertEqual(parsed["sections"][1]["schema"], "zero.dump.test.v1")
        self.assertEqual(parsed["sections"][1]["fields"], {"test_result": "pass"})

    def test_rejects_missing_unknown_or_mismatched_classification(self) -> None:
        cases = (
            dump().replace(b"kind=fatal ", b"", 1),
            dump().replace(b"reason=panic", b"reason=unknown", 1),
            dump().replace(b"kind=fatal reason=panic", b"kind=completion reason=panic", 1),
            dump().replace(b"trigger=guest", b"trigger=host", 1),
        )
        for malformed in cases:
            with self.subTest(malformed=malformed.splitlines()[0]), \
                    self.assertRaises(DumpDecodeError):
                decode_dump(malformed)

    def test_rejects_test_result_mismatch_or_extra_fields(self) -> None:
        with self.assertRaisesRegex(DumpDecodeError, "contradicts"):
            decode_dump(test_dump("pass").replace(
                b"reason=test-pass", b"reason=test-fail", 1,
            ))
        with self.assertRaisesRegex(DumpDecodeError, "test fields"):
            decode_dump(test_dump("pass").replace(
                b"test_result=pass", b"test_result=pass extra=value", 1,
            ))

    def test_rejects_missing_duplicate_or_wrong_primary_section(self) -> None:
        primary = b"zero.dump.test.v1 begin\ntest_result=pass\nzero.dump.test.v1 end\n"
        with self.assertRaisesRegex(DumpDecodeError, "exactly one"):
            decode_dump(test_dump("pass").replace(primary, b"", 1))
        with self.assertRaisesRegex(DumpDecodeError, "exactly one"):
            decode_dump(test_dump("pass").replace(primary, primary + primary, 1))
        with self.assertRaisesRegex(DumpDecodeError, "primary section"):
            decode_dump(test_dump("pass").replace(
                b"zero.dump.test.v1", b"zero.dump.panic.v1",
            ))

    def test_preserves_secondary_sections_for_completion(self) -> None:
        parsed = decode_dump(test_dump("pass"))
        schemas = [section["schema"] for section in parsed["sections"]]
        self.assertIn("zero.dump.stack.v1", schemas)
        self.assertIn("zero.dump.ring.v1", schemas)

    def test_decodes_strict_production_acceptance_completion(self) -> None:
        parsed = decode_dump(production_dump())
        self.assertEqual(parsed["envelope"]["reason"], "production-acceptance")
        self.assertEqual(parsed["sections"][1]["fields"]["profile"], "generic")

    def test_decodes_diagnostic_nmi_snapshot(self) -> None:
        parsed = decode_dump(diagnostic_dump())
        self.assertEqual(parsed["envelope"]["reason"], "nmi-snapshot")
        self.assertEqual(parsed["envelope"]["kind"], "diagnostic")
        self.assertEqual(parsed["envelope"]["entry"], "architectural-nmi")
        self.assertEqual(parsed["envelope"]["origin"], "unknown")
        diagnostic = next(section for section in parsed["sections"]
                          if section["schema"] == "zero.dump.diagnostic.v1")
        self.assertEqual(diagnostic["fields"]["entry"], "architectural-nmi")
        self.assertEqual(diagnostic["fields"]["origin"], "unknown")
        self.assertEqual(diagnostic["fields"]["source"], "ist")
        self.assertEqual(diagnostic["fields"]["vector"], "0000000000000002")

    def test_rejects_diagnostic_snapshot_without_diagnostic_section(self) -> None:
        without_diagnostic = diagnostic_dump().replace(
            b"zero.dump.diagnostic.v1 begin\n"
            b"entry=architectural-nmi origin=unknown source=ist "
            b"vector=0000000000000002 rip=0000000000003000 cs=0000000000000008 "
            b"rflags=0000000000000202 rsp=0000000000004000\n"
            b"zero.dump.diagnostic.v1 end\n",
            b"",
        )
        with self.assertRaisesRegex(DumpDecodeError, "diagnostic.v1"):
            decode_dump(without_diagnostic)

    def test_rejects_diagnostic_snapshot_with_incomplete_stop(self) -> None:
        incomplete_stop = diagnostic_dump().replace(
            b"zero.dump.stop.v1 targets=0000000000000003 acknowledgements=0000000000000003 "
            b"stop_available=0000000000000001 delivery_failed=0000000000000000 status=complete\n",
            b"zero.dump.stop.v1 targets=0000000000000003 acknowledgements=0000000000000002 "
            b"stop_available=0000000000000001 delivery_failed=0000000000000000 status=incomplete\n",
        )
        with self.assertRaisesRegex(DumpDecodeError, "complete stop.v1"):
            decode_dump(incomplete_stop)

    def test_rejects_diagnostic_snapshot_with_unreadable_ring(self) -> None:
        unreadable_ring = diagnostic_dump().replace(
            b"zero.dump.ring.v1 begin status=ok", b"zero.dump.ring.v1 begin status=changed",
        )
        with self.assertRaisesRegex(DumpDecodeError, "readable ring.v1"):
            decode_dump(unreadable_ring)

    def test_rejects_diagnostic_snapshot_with_production_evidence(self) -> None:
        with_production = diagnostic_dump().replace(
            b"zero.dump.ring.v1 begin", b"zero.dump.production.v1 begin\n"
            b"personality=acceptance-completion profile=generic device_profile=none "
            b"assertion=ready authority=committed status=pass\n"
            b"zero.dump.production.v1 end\nzero.dump.ring.v1 begin",
        )
        with self.assertRaisesRegex(DumpDecodeError, "primary section"):
            decode_dump(with_production)

    def test_rejects_production_section_reason_or_profile_mismatch(self) -> None:
        with self.assertRaisesRegex(DumpDecodeError, "primary section"):
            decode_dump(production_dump().replace(
                b"kind=completion reason=production-acceptance trigger=guest",
                b"kind=fatal reason=panic trigger=guest", 1,
            ))
        with self.assertRaisesRegex(DumpDecodeError, "device profile"):
            decode_dump(production_dump(b"device-acceptance", b"none"))

    def test_rejects_production_completion_without_complete_stop_or_ring(self) -> None:
        without_stop = production_dump().replace(
            b"zero.dump.stop.v1 targets=0000000000000000 acknowledgements=0000000000000000 "
            b"stop_available=0000000000000001 delivery_failed=0000000000000000 status=complete\n",
            b"",
        )
        with self.assertRaisesRegex(DumpDecodeError, "complete stop.v1"):
            decode_dump(without_stop)
        unreadable_ring = production_dump().replace(
            b"zero.dump.ring.v1 begin status=ok", b"zero.dump.ring.v1 begin status=changed",
        )
        with self.assertRaisesRegex(DumpDecodeError, "readable ring.v1"):
            decode_dump(unreadable_ring)

    def test_rejects_malformed_or_missing_boot_nonce(self) -> None:
        malformed = dump().replace(
            b"source=rdseed nonce=00112233445566778899aabbccddeeff",
            b"source=none nonce=00112233445566778899aabbccddeeff",
        )
        with self.assertRaisesRegex(DumpDecodeError, "boot nonce is malformed"):
            decode_dump(malformed)
        missing = dump().replace(
            b"zero.dump.boot.v1 status=available source=rdseed "
            b"nonce=00112233445566778899aabbccddeeff\n", b"",
        )
        with self.assertRaisesRegex(DumpDecodeError, "exactly one boot.v1"):
            decode_dump(missing)

    def test_accepts_explicitly_unavailable_boot_nonce(self) -> None:
        parsed = decode_dump(dump().replace(
            b"status=available source=rdseed "
            b"nonce=00112233445566778899aabbccddeeff",
            b"status=unavailable source=none nonce=unavailable",
        ))
        self.assertEqual(parsed["sections"][0]["fields"]["status"], "unavailable")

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

    def test_rejects_incomplete_capture_claimed_complete(self) -> None:
        malformed = dump().replace(
            b"targeted_cpus=0000000000000000 targeted_committed=0000000000000000",
            b"targeted_cpus=0000000000000001 targeted_committed=0000000000000000",
        )
        with self.assertRaisesRegex(DumpDecodeError, "status contradicts"):
            decode_dump(malformed)

    def test_rejects_local_capture_not_in_committed_count(self) -> None:
        malformed = dump().replace(
            b"committed_cpus=0000000000000001",
            b"committed_cpus=0000000000000000",
        )
        with self.assertRaisesRegex(DumpDecodeError, "counters or local record"):
            decode_dump(malformed)

    def test_rejects_committed_capture_without_source(self) -> None:
        malformed = dump().replace(
            b"local_source=0000000000000003", b"local_source=0000000000000000",
        )
        with self.assertRaisesRegex(DumpDecodeError, "committed local record"):
            decode_dump(malformed)

    def test_rejects_missing_capture_with_evidence(self) -> None:
        malformed = dump().replace(
            b"status=complete", b"status=incomplete", 1,
        ).replace(
            b"local_status=committed", b"local_status=missing",
        )
        with self.assertRaisesRegex(DumpDecodeError, "missing local record"):
            decode_dump(malformed)

    def test_accepts_capture_between_idt_and_readiness(self) -> None:
        degraded = dump().replace(
            b"status=complete ready_cpus=0000000000000001",
            b"status=incomplete ready_cpus=0000000000000000",
        ).replace(
            b"local_status=committed local_source=0000000000000003 "
            b"local_vector=0000000000000000 local_rip=0000000000001000",
            b"local_status=missing local_source=0000000000000000 "
            b"local_vector=0000000000000000 local_rip=0000000000000000",
        )
        decode_dump(degraded)

    def test_decodes_full_per_cpu_crash_record(self) -> None:
        parsed = decode_dump(cpus_dump())
        section = next(section for section in parsed["sections"]
                       if section["schema"] == "zero.dump.cpus.v1")
        record = section["crash_records"][0]
        self.assertEqual(record["slot_state"], "committed")
        self.assertEqual(record["source"], 3)
        self.assertEqual(record["rip"], "0000000000001000")
        self.assertIn("CPU crash record:", format_dump(parsed))

    def test_rejects_cpu_record_capture_count_mismatch(self) -> None:
        malformed = cpus_dump().replace(
            b"committed_cpus=0000000000000001",
            b"committed_cpus=0000000000000002",
        )
        with self.assertRaisesRegex(DumpDecodeError, "counts contradict"):
            decode_dump(malformed)

    def test_rejects_cpu_record_with_unknown_source(self) -> None:
        data = cpus_dump()
        marker = b"\nzero.dump.cpus.v1 end"
        before, after = data.split(marker, 1)
        lines = before.splitlines()
        payload = bytearray.fromhex(lines[-1].decode())
        payload[6] = 4
        lines[-1] = payload.hex().encode()
        malformed = b"\n".join(lines) + marker + after
        with self.assertRaisesRegex(DumpDecodeError, "invalid source"):
            decode_dump(malformed)

    def test_rejects_truncated_cpu_section_below_capacity(self) -> None:
        malformed = cpus_dump().replace(
            b"status=complete encoding=hex total_cpus=0000000000000001",
            b"status=truncated encoding=hex total_cpus=0000000000000002",
        )
        with self.assertRaisesRegex(DumpDecodeError, "count exceeds"):
            decode_dump(malformed)

    def test_rejects_cpu_section_without_strict_stop_record(self) -> None:
        malformed = cpus_dump().replace(
            b"zero.dump.stop.v1 targets=0000000000000000 ",
            b"zero.dump.stop.v1 ",
        )
        with self.assertRaisesRegex(DumpDecodeError, "stop.v1 fields"):
            decode_dump(malformed)

    def test_rejects_targeted_local_cpu_record(self) -> None:
        data = cpus_dump()
        marker = b"\nzero.dump.cpus.v1 end"
        before, after = data.split(marker, 1)
        lines = before.splitlines()
        payload = bytearray.fromhex(lines[-1].decode())
        payload[5] |= 0x02
        lines[-1] = payload.hex().encode()
        malformed = b"\n".join(lines) + marker + after
        with self.assertRaisesRegex(DumpDecodeError, "target/ACK invariants"):
            decode_dump(malformed)

    def test_rejects_committed_capture_without_local_cpu(self) -> None:
        data = cpus_dump()
        marker = b"\nzero.dump.cpus.v1 end"
        before, after = data.split(marker, 1)
        lines = before.splitlines()
        payload = bytearray.fromhex(lines[-1].decode())
        payload[5] &= ~0x08
        lines[-1] = payload.hex().encode()
        malformed = b"\n".join(lines) + marker + after
        with self.assertRaisesRegex(DumpDecodeError, "local status contradicts"):
            decode_dump(malformed)

    def test_rejects_stop_status_contradiction_with_cpu_records(self) -> None:
        malformed = cpus_dump().replace(
            b"delivery_failed=0000000000000000 status=complete",
            b"delivery_failed=0000000000000001 status=complete",
        )
        with self.assertRaisesRegex(DumpDecodeError, "stop.v1 values"):
            decode_dump(malformed)

    def test_decodes_structured_diagnostic_sidecar(self) -> None:
        parsed = decode_dump(sidecar_dump())
        sidecar = parsed["sections"][-1]
        records = sidecar["diagnostic_records"]

        self.assertEqual(sidecar["schema"], "zero.dump.sidecar.v1")
        self.assertEqual(records[0]["sequence"], "0000000000000001")
        self.assertEqual(records[0]["status"], -7)
        self.assertIn("diagnostic record:", format_dump(parsed))

    def test_rejects_sidecar_integrity_mismatch(self) -> None:
        malformed = sidecar_dump().replace(
            b"arg3=0000000000000004", b"arg3=0000000000000005", 1,
        )
        with self.assertRaisesRegex(DumpDecodeError, "integrity mismatch"):
            decode_dump(malformed)

    def test_accepts_sidecar_missing_slot_evidence(self) -> None:
        missing = sidecar_dump().replace(
            b"first_sequence=0000000000000001 next_sequence=0000000000000001 "
            b"copied_records=0000000000000001 missing_records=0000000000000000",
            b"first_sequence=0000000000000001 next_sequence=0000000000000002 "
            b"copied_records=0000000000000001 missing_records=0000000000000001",
        )
        self.assertEqual(
            decode_dump(missing)["sections"][-1]["diagnostic_records"][0]["sequence"],
            "0000000000000001",
        )

    def test_rejects_noncanonical_sidecar_integer(self) -> None:
        malformed = sidecar_dump().replace(
            b"event=0000000000000007", b"event=0007", 1,
        )
        with self.assertRaisesRegex(DumpDecodeError, "fixed-width lowercase hex"):
            decode_dump(malformed)

    def test_rejects_sidecar_sequence_beyond_capacity(self) -> None:
        malformed = sidecar_dump().replace(
            b"next_sequence=0000000000000001",
            b"next_sequence=0000000000000101",
            1,
        )
        with self.assertRaisesRegex(DumpDecodeError, "exceeds sidecar.v1 capacity"):
            decode_dump(malformed)

    def test_rejects_drops_before_sidecar_is_full(self) -> None:
        malformed = sidecar_dump().replace(
            b"dropped_records=0000000000000000",
            b"dropped_records=0000000000000001",
            1,
        )
        with self.assertRaisesRegex(DumpDecodeError, "require a full sidecar"):
            decode_dump(malformed)

    def test_decodes_formatted_message_records(self) -> None:
        parsed = decode_dump(messages_dump())
        messages = parsed["sections"][-1]
        records = messages["message_records"]

        self.assertEqual(messages["schema"], "zero.dump.messages.v1")
        self.assertEqual(records[0]["message"], 0x100)
        self.assertEqual(records[0]["arg1"], "0000000000001000")
        self.assertIn("formatted message record:", format_dump(parsed))

    def test_rejects_message_integrity_mismatch(self) -> None:
        malformed = messages_dump().replace(
            b"arg2=0000000000000030", b"arg2=0000000000000031", 1,
        )
        with self.assertRaisesRegex(DumpDecodeError, "integrity mismatch"):
            decode_dump(malformed)

    def test_rejects_message_catalog_mismatch(self) -> None:
        malformed = messages_dump().replace(
            b"arg1=0000000000001000", b"arg1=0000000000002000", 1,
        )
        integrity = 1469598103934665603
        for value in (1, 0x100, 1, 0, 10, 8192, 48, 0):
            integrity = _mix_integrity(integrity, value)
        malformed = malformed.replace(
            messages_dump().split(b"integrity=", 1)[1].splitlines()[0],
            f"{integrity:016x}".encode(), 1,
        )
        with self.assertRaisesRegex(DumpDecodeError, "catalog ABI"):
            decode_dump(malformed)

    def test_rejects_message_overwrite_bounds_mismatch(self) -> None:
        malformed = messages_dump().replace(
            b"overwritten_records=0000000000000000",
            b"overwritten_records=0000000000000001", 1,
        )
        with self.assertRaisesRegex(DumpDecodeError, "overwrite bounds"):
            decode_dump(malformed)

    def test_decodes_boot_topology_message(self) -> None:
        topology = messages_dump().replace(
            b"message=0000000000000100", b"message=0000000000000101", 1,
        ).replace(
            b"arg0=000000000000000a", b"arg0=0000000000000004", 1,
        ).replace(
            b"arg1=0000000000001000", b"arg1=0000000000000004", 1,
        ).replace(
            b"arg2=0000000000000030", b"arg2=0000000000000000", 1,
        )
        integrity = 1469598103934665603
        for value in (1, 0x101, 1, 0, 4, 4, 0, 0):
            integrity = _mix_integrity(integrity, value)
        topology = topology.replace(
            messages_dump().split(b"integrity=", 1)[1].splitlines()[0],
            f"{integrity:016x}".encode(), 1,
        )
        record = decode_dump(topology)["sections"][-1]["message_records"][0]
        self.assertEqual(record["message"], 0x101)
        self.assertEqual(record["arg1"], "0000000000000004")

    def test_decodes_boot_cache_message(self) -> None:
        cache = messages_dump().replace(
            b"message=0000000000000100", b"message=0000000000000102", 1,
        ).replace(
            b"arg0=000000000000000a", b"arg0=0000000000000040", 1,
        ).replace(
            b"arg1=0000000000001000", b"arg1=0000000000000003", 1,
        ).replace(
            b"arg2=0000000000000030", b"arg2=0000000000000001", 1,
        )
        integrity = 1469598103934665603
        for value in (1, 0x102, 1, 0, 64, 3, 1, 0):
            integrity = _mix_integrity(integrity, value)
        cache = cache.replace(
            messages_dump().split(b"integrity=", 1)[1].splitlines()[0],
            f"{integrity:016x}".encode(), 1,
        )
        record = decode_dump(cache)["sections"][-1]["message_records"][0]
        self.assertEqual(record["message"], 0x102)
        self.assertEqual(record["arg0"], "0000000000000040")

    def test_decodes_boot_pci_summary_message(self) -> None:
        pci = messages_dump().replace(
            b"message=0000000000000100", b"message=0000000000000103", 1,
        ).replace(
            b"arg0=000000000000000a", b"arg0=0000000000000028", 1,
        ).replace(
            b"arg1=0000000000001000", b"arg1=0000000000000020", 1,
        ).replace(
            b"arg2=0000000000000030", b"arg2=0000000000000020", 1,
        ).replace(
            b"arg3=0000000000000000", b"arg3=0000000000000001", 1,
        )
        integrity = 1469598103934665603
        for value in (1, 0x103, 1, 0, 40, 32, 32, 1):
            integrity = _mix_integrity(integrity, value)
        pci = pci.replace(
            messages_dump().split(b"integrity=", 1)[1].splitlines()[0],
            f"{integrity:016x}".encode(), 1,
        )
        record = decode_dump(pci)["sections"][-1]["message_records"][0]
        self.assertEqual(record["message"], 0x103)
        self.assertEqual(record["arg3"], "0000000000000001")

    def test_decodes_boot_acpi_table_summary_message(self) -> None:
        acpi = messages_dump().replace(
            b"message=0000000000000100", b"message=0000000000000104", 1,
        ).replace(
            b"arg0=000000000000000a", b"arg0=0000000000000010", 1,
        ).replace(
            b"arg1=0000000000001000", b"arg1=000000000000000f", 1,
        ).replace(
            b"arg2=0000000000000030", b"arg2=000000000000001f", 1,
        )
        integrity = 1469598103934665603
        for value in (1, 0x104, 1, 0, 16, 0x0f, 0x1f, 0):
            integrity = _mix_integrity(integrity, value)
        acpi = acpi.replace(
            messages_dump().split(b"integrity=", 1)[1].splitlines()[0],
            f"{integrity:016x}".encode(), 1,
        )
        record = decode_dump(acpi)["sections"][-1]["message_records"][0]
        self.assertEqual(record["message"], 0x104)
        self.assertEqual(record["arg1"], "000000000000000f")

    def test_decodes_capability_only_vtd_catalog(self) -> None:
        parsed = decode_dump(catalog_messages_dump([
            (0x105, (39, 1, 1, 1 << 32)),
            (0x108, (0, 0, 0xfed90000, 0x10)),
            (0x109, (0, 0x1234, 0x5678, 0)),
            (0x106, (3, 1, 1, 1)),
            (0x107, (1, 1, 1, 258)),
        ]))
        messages = parsed["sections"][-1]["message_records"]
        self.assertEqual([record["message"] for record in messages],
                         [0x105, 0x108, 0x109, 0x106, 0x107])

    def test_decodes_deny_all_vtd_catalog(self) -> None:
        parsed = decode_dump(catalog_messages_dump([
            (0x105, (39, 1, 1, 1 << 32)),
            (0x108, (0, 0, 0xfed90000, 0x10)),
            (0x109, (0, 0x1234, 0x5678, 1)),
            (0x106, (5, 5, 1, 2)),
            (0x10a, (1, 1, 1, 1)),
            (0x10b, (1, 1, 1, 0)),
            (0x107, (2, 1, 1, 258)),
        ]))
        messages = parsed["sections"][-1]["message_records"]
        self.assertEqual(messages[-2]["message"], 0x10B)

    def test_decodes_platform_summary_catalog(self) -> None:
        record = decode_dump(catalog_messages_dump([
            (0x10c, (1, 1, 4, 1)),
        ]))["sections"][-1]["message_records"][0]
        self.assertEqual(record["message"], 0x10C)
        with self.assertRaisesRegex(DumpDecodeError, "catalog ABI"):
            decode_dump(catalog_messages_dump([(0x10c, (1, 1, 5, 1))]))

    def test_rejects_incomplete_vtd_unit_pair(self) -> None:
        malformed = catalog_messages_dump([
            (0x105, (39, 1, 1, 1 << 32)),
            (0x108, (0, 0, 0xfed90000, 0x10)),
            (0x106, (3, 1, 1, 1)),
            (0x107, (1, 1, 1, 258)),
        ])
        with self.assertRaisesRegex(DumpDecodeError, "record set is inconsistent"):
            decode_dump(malformed)

    def test_rejects_incomplete_envelope(self) -> None:
        with self.assertRaises(DumpDecodeError):
            decode_dump(dump().replace(b"zero.dump.envelope.v1 end\n", b""))

    def test_filters_sections_by_repeated_include_and_exclude_patterns(self) -> None:
        parsed = filter_dump(decode_dump(dump()), ["zero.dump.*"], ["zero.dump.ring.v1"])
        self.assertEqual(
            [section["schema"] for section in parsed["sections"]],
            ["zero.dump.boot.v1", "zero.dump.panic.v1", "zero.dump.stack.v1", "zero.dump.stop.v1",
             "zero.dump.capture.v1"],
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
