from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from dump_decode import DumpDecodeError, decode_dump


def root_terminal(record: str | None = None) -> bytes:
    if record is None:
        record = (
            "main_state=exited main_source=thread-exit main_status_state=not-applicable "
            "primary_state=absent stop_available=0000000000000001 "
            "delivery_failed=0000000000000000 targets=0000000000000000 "
            "acknowledgements=0000000000000000 started_cpu_coverage=unknown "
            "started=0000000000000000 skipped_unusable=0000000000000000 stop_status=unknown "
            "report_delivery=0000000000000001"
        )
    return (
        "zero.dump.envelope.v1 begin kind=termination reason=root-main-thread-exit trigger=guest build_id=unknown\n"
        "zero.dump.boot.v1 status=unavailable source=none nonce=unavailable\n"
        "zero.dump.root-terminal.experimental begin\n" + record + "\n"
        "zero.dump.root-terminal.experimental end\n"
        "zero.dump.envelope.v1 end\n"
    ).encode()


class RootTerminalTests(unittest.TestCase):
    def decode(self, raw: bytes):
        try:
            return decode_dump(raw)
        except DumpDecodeError as error:
            self.fail(f"confirmed root terminal contract rejected: {error}")

    def test_canonical_spaces_raw_transport(self):
        raw = root_terminal()
        self.decode(raw.replace(b"\n", b"\r\n"))
        for old in (b"begin kind", b"status=unavailable source", b"main_state=exited main_source"):
            for separator in (b"\t", b"  ", b"\v", b"\xc2\xa0"):
                with self.subTest(old=old, separator=separator), self.assertRaises(DumpDecodeError):
                    decode_dump(raw.replace(old, old.replace(b" ", separator)))

    def test_canonical_spaces_direct_schema(self):
        from dump_schemas import decode_root_terminal, DumpSchemaError
        record = root_terminal().decode().splitlines()[3]
        for separator in ("\t", "  ", "\v", "\u00a0"):
            with self.subTest(separator=separator), self.assertRaises(DumpSchemaError):
                decode_root_terminal({"begin_fields": {}, "end_fields": {},
                                      "records": [record.replace(" ", separator, 1)]})

    def test_bare_main_exit_raw_transport_without_ring(self):
        result = self.decode(root_terminal())
        fields = result["sections"][1]["fields"]
        self.assertEqual(fields["main_status_state"], "not-applicable")
        self.assertNotIn("main_status", fields)
        self.assertEqual(fields["primary_state"], "absent")
        self.assertEqual(fields["stop_status"], "unknown")

    def test_unknown_coverage_cannot_claim_complete_even_zero_targets(self):
        self.decode(root_terminal())
        with self.assertRaises(DumpDecodeError):
            decode_dump(root_terminal().replace(b"stop_status=unknown", b"stop_status=complete"))

    def test_proven_coverage_allows_complete_stop(self):
        raw = (root_terminal()
               .replace(b"targets=0000000000000000", b"targets=0000000000000003")
               .replace(b"acknowledgements=0000000000000000",
                        b"acknowledgements=0000000000000003")
               .replace(b"started_cpu_coverage=unknown", b"started_cpu_coverage=proven")
               .replace(b"started=0000000000000000", b"started=0000000000000003")
               .replace(b"stop_status=unknown", b"stop_status=complete"))
        fields = self.decode(raw)["sections"][1]["fields"]
        self.assertEqual(fields["started_cpu_coverage"], "proven")
        self.assertEqual(fields["stop_status"], "complete")

    def test_proven_coverage_still_rejects_missing_acknowledgement(self):
        raw = (root_terminal()
               .replace(b"targets=0000000000000000", b"targets=0000000000000003")
               .replace(b"started_cpu_coverage=unknown", b"started_cpu_coverage=proven")
               .replace(b"started=0000000000000000", b"started=0000000000000003")
               .replace(b"stop_status=unknown", b"stop_status=complete"))
        with self.assertRaises(DumpDecodeError):
            decode_dump(raw)

    def test_proven_coverage_requires_evidence_of_started_cpus(self):
        raw = (root_terminal()
               .replace(b"targets=0000000000000000", b"targets=0000000000000003")
               .replace(b"acknowledgements=0000000000000000",
                        b"acknowledgements=0000000000000003")
               .replace(b"started_cpu_coverage=unknown", b"started_cpu_coverage=proven")
               .replace(b"stop_status=unknown", b"stop_status=complete"))
        with self.assertRaises(DumpDecodeError):
            decode_dump(raw)

    def test_delivery_zero_is_rejected(self):
        with self.assertRaises(DumpDecodeError):
            decode_dump(root_terminal().replace(
                b"report_delivery=0000000000000001", b"delivery=0000000000000000"))

    def test_bare_exit_does_not_fabricate_zero_status(self):
        self.decode(root_terminal())
        with self.assertRaises(DumpDecodeError):
            decode_dump(root_terminal().replace(
                b"main_status_state=not-applicable",
                b"main_status_state=known main_status=0000000000000000"))

    def test_minimal_envelope_rejects_image_base(self):
        self.decode(root_terminal())
        with self.assertRaises(DumpDecodeError):
            decode_dump(root_terminal().replace(b"build_id=unknown", b"build_id=unknown image_base=0000000000000000"))

    def test_distinct_process_primary_is_preserved(self):
        raw = root_terminal().replace(b"primary_state=absent", b"primary_state=present primary_reason=normal primary_status_state=known primary_status=000000000000002a")
        fields = self.decode(raw)["sections"][1]["fields"]
        self.assertEqual(fields["primary_status"], "000000000000002a")
        self.assertEqual(fields["main_source"], "thread-exit")

    def test_root_primary_cannot_hide_in_unrelated_fatal_envelope(self):
        with self.assertRaises(DumpDecodeError):
            decode_dump(root_terminal().replace(
                b"kind=termination reason=root-main-thread-exit", b"kind=fatal reason=panic"))

    def test_raw_unknown_schema_and_extra_sections_are_rejected(self):
        for schema in (b"zero.dump.root-terminal.future", b"zero.dump.stop.v1"):
            with self.subTest(schema=schema), self.assertRaises(DumpDecodeError):
                decode_dump(root_terminal().replace(b"zero.dump.root-terminal.experimental", schema))

    def test_production_consumer_rejects_unknown_stop_without_ring_fallback(self):
        from production_runner import _validate_root_layout_completion
        with self.assertRaisesRegex(RuntimeError, "coverage unknown"):
            _validate_root_layout_completion(self.decode(root_terminal()), "generic")

    def test_terminal_rejects_ring_and_capture_sections(self):
        self.decode(root_terminal())
        for section in ("ring", "capture", "stack"):
            extra = f"zero.dump.{section}.v1 begin\nzero.dump.{section}.v1 end\n".encode()
            with self.subTest(section=section), self.assertRaises(DumpDecodeError):
                decode_dump(root_terminal().replace(b"zero.dump.envelope.v1 end", extra + b"zero.dump.envelope.v1 end"))

    def test_claimant_keeps_if_off_and_uses_ranked_lifo_unlock(self):
        root = Path(__file__).resolve().parents[3]
        source = (root / "src/arch/x86_64/kernel/sched.c").read_text()
        start = source.index("static void root_main_exit_unlocked(")
        body = source[start:source.index("#ifdef QEMU_INTEGRATION_TEST", start)]
        self.assertLess(body.index("thread->state = THREAD_EXITED"), body.index("root_main.claimed = true"))
        self.assertLess(body.index("ranked_spinlock_release(&thread->process->state_lock, flags & ~BIT(9))"),
                        body.index("ranked_spinlock_release(&sched_lock, 0)"))
        self.assertLess(body.index("ranked_spinlock_release(&sched_lock, 0)"), body.index("x86_terminal_root_main_exit(&facts)"))
        self.assertNotIn("thread_account_exit", body)
        self.assertNotIn("process_complete_exit", body)

    def test_deleted_production_acceptance_is_not_a_compatibility_identity(self):
        from tools.scaffold.tests.test_dump_decode import production_dump
        with self.assertRaises(DumpDecodeError):
            decode_dump(production_dump())


if __name__ == "__main__":
    unittest.main()
