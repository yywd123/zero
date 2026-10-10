from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import conditions


class ConditionTests(unittest.TestCase):
    def test_catalog_condition_uses_discovered_count(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "serial.log"
            log.write_text("test: complete iterations=1 executed=3 skipped=0 failures=0 PASS\n", encoding="utf-8")
            result = conditions.evaluate(
                {"inventory": {
                    "source": "build.test-catalog", "parser": "test-catalog.v1",
                    "match_policy": "catalog-complete", "match_data": True,
                }},
                log_path=log, run_spec={"discovered_test_count": 3},
            )
        self.assertEqual(result[0]["status"], "PASS")
        self.assertEqual(result[0]["observed"]["discovered"], 3)

    def test_all_conditions_are_reported_when_one_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "serial.log"
            log.write_text("endpoint.complete\n", encoding="utf-8")
            result = conditions.evaluate(
                {
                    "inventory": {
                        "source": "build.test-catalog", "parser": "test-catalog.v1",
                        "match_policy": "catalog-complete", "match_data": True,
                    },
                    "marker": {
                        "source": "serial.records", "parser": "text-records.v1",
                        "match_policy": "equals", "match_data": 1, "record": "endpoint.complete",
                    },
                },
                log_path=log, run_spec={"discovered_test_count": 1},
            )
        self.assertEqual([item["condition_id"] for item in result], ["inventory", "marker"])
        self.assertEqual(result[0]["status"], "ERROR")
        self.assertEqual(result[1]["status"], "PASS")

    def test_unknown_parser_is_structured_error(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = conditions.evaluate(
                {"unknown": {
                    "source": "x", "parser": "not-built-in",
                    "match_policy": "equals", "match_data": True,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
            )
        self.assertEqual(result[0]["status"], "ERROR")
        self.assertIn("unsupported parser", result[0]["failure_reason"])

    def test_root_terminal_field_selects_unique_schema(self) -> None:
        from test_root_terminal import root_terminal
        from dump_decode import decode_dump
        raw = root_terminal().replace(b"main_source=thread-exit main_status_state=not-applicable",
            b"main_source=process-exit main_status_state=known main_status=0000000000000001")
        with tempfile.TemporaryDirectory() as directory:
            result = conditions.evaluate({"status": {
                "source": "terminal.dump", "parser": "terminal-dump.v1",
                "section": "zero.dump.root-terminal.experimental", "field": "fields.main_status",
                "match_policy": "equals", "match_data": "0000000000000001"}},
                log_path=Path(directory) / "missing", run_spec=None, decoded_dump=decode_dump(raw))
        self.assertEqual(result[0]["status"], "PASS")

    def test_terminal_dump_condition_uses_decoded_schema_data(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = conditions.evaluate(
                {"envelope": {
                    "source": "terminal.dump", "parser": "terminal-dump.v1",
                    "field": "envelope.reason", "match_policy": "equals", "match_data": "panic",
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
                decoded_dump={"envelope": {"reason": "panic"}},
            )
        self.assertEqual(result[0]["status"], "PASS")
        self.assertEqual(result[0]["observed"]["value"], "panic")

    def test_terminal_dump_condition_supports_policies(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = conditions.evaluate(
                {"status": {
                    "source": "terminal.dump", "parser": "terminal-dump.v1",
                    "field": "status.code", "match_policy": "one-of",
                    "match_data": ["panic", "exception"],
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
                decoded_dump={"status": {"code": "exception"}},
            )
        self.assertEqual(result[0]["status"], "PASS")

    def test_terminal_dump_condition_supports_numeric_comparison(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = conditions.evaluate(
                {"code": {
                    "source": "terminal.dump", "parser": "terminal-dump.v1",
                    "field": "status.code", "match_policy": "greater-than",
                    "match_data": 3,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
                decoded_dump={"status": {"code": "7"}},
            )
        self.assertEqual(result[0]["status"], "PASS")

    def test_dump_text_condition_counts_ring_records(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            dump = {"sections": [{
                "schema": "zero.dump.ring.v1",
                "payload": {"encoding": "bytes", "hex": "6f6b0a",
                            "text": "[0.000] zero: production init ready\n[0.000] zero: production lifecycle verified\n"},
            }]}
            result = conditions.evaluate(
                {"ready": {
                    "source": "terminal.dump", "parser": "dump-text.v1",
                    "section": "zero.dump.ring.v1", "record": "zero: production init ready",
                    "match_policy": "equals", "match_data": 1,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None, decoded_dump=dump,
            )
        self.assertEqual(result[0]["status"], "PASS")
        self.assertEqual(result[0]["observed"]["count"], 1)

    def test_dump_text_exact_record_rejects_errno_prefix_and_extra_text(self) -> None:
        record = "panic: efi: boot environment begin failed: -2"
        for actual, status, count in ((record, "PASS", 1),
                                      (record + "2", "FAIL", 0),
                                      (record + " trailing", "FAIL", 0)):
            with self.subTest(actual=actual), tempfile.TemporaryDirectory() as directory:
                result = conditions.evaluate({"rejection": {
                    "source": "terminal.dump", "parser": "dump-text.v1",
                    "section": "zero.dump.panic.v1", "record": record,
                    "record_match_policy": "exact", "match_policy": "equals", "match_data": 1,
                }}, log_path=Path(directory) / "absent", run_spec=None,
                    decoded_dump={"sections": [{"schema": "zero.dump.panic.v1",
                                                "records": [actual]}]})
                self.assertEqual(result[0]["status"], status)
                self.assertEqual(result[0]["observed"]["count"], count)

    def test_dump_text_condition_counts_panic_records(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            dump = {"sections": [{
                "schema": "zero.dump.panic.v1",
                "records": ["panic: production init exited: status=1 reason=1", "caller=[...]"],
            }]}
            result = conditions.evaluate(
                {"panic": {
                    "source": "terminal.dump", "parser": "dump-text.v1",
                    "section": "zero.dump.panic.v1", "record": "panic: production init exited: status=1",
                    "match_policy": "greater-than", "match_data": 0,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None, decoded_dump=dump,
            )
        self.assertEqual(result[0]["status"], "PASS")

    def test_dump_text_condition_rejects_wrong_section_count(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            dump = {"sections": []}
            result = conditions.evaluate(
                {"missing": {
                    "source": "terminal.dump", "parser": "dump-text.v1",
                    "section": "zero.dump.ring.v1", "record": "x",
                    "match_policy": "equals", "match_data": 1,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None, decoded_dump=dump,
            )
        self.assertEqual(result[0]["status"], "ERROR")

    def test_dump_text_condition_falls_back_to_scalar_fields(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            dump = {"sections": [{
                "schema": "zero.dump.production.v1",
                "fields": {"personality": "acceptance-completion", "profile": "generic",
                           "status": "pass"},
                "records": [],
            }]}
            result = conditions.evaluate(
                {"profile": {
                    "source": "terminal.dump", "parser": "dump-text.v1",
                    "section": "zero.dump.production.v1", "record": "profile=generic",
                    "match_policy": "greater-than", "match_data": 0,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None, decoded_dump=dump,
            )
        self.assertEqual(result[0]["status"], "PASS")
        self.assertEqual(result[0]["observed"]["count"], 1)

    def test_diagnostic_record_condition_filters_fixed_fields(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            dump = {"sections": [{
                "schema": "zero.dump.sidecar.v1",
                "diagnostic_records": [{
                    "sequence": "0000000000000007",
                    "event": 0x208,
                    "status": 0,
                    "flags": 2,
                    "arg0": "0000000000000001",
                    "arg1": "0000000000000001",
                    "arg2": "0000000000000001",
                    "arg3": "0000000000000001",
                }],
            }]}
            result = conditions.evaluate(
                {"vtd_active": {
                    "source": "terminal.dump", "parser": "diagnostic-record.v1",
                    "event": "VTD_ACTIVE", "status": 0, "flags_all": 2,
                    "arg0": 1, "arg1": 1, "arg2": 1, "arg3": 1,
                    "match_policy": "equals", "match_data": 1,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
                decoded_dump=dump,
            )
        self.assertEqual(result[0]["status"], "PASS")
        self.assertEqual(result[0]["observed"]["event_id"], 0x208)
        self.assertEqual(result[0]["observed"]["sequences"], ["0000000000000007"])

    def test_diagnostic_record_condition_requires_strict_sidecar(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = conditions.evaluate(
                {"ready": {
                    "source": "terminal.dump", "parser": "diagnostic-record.v1",
                    "event": "PRODUCTION_READY",
                    "match_policy": "equals", "match_data": 1,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
                decoded_dump={"sections": []},
            )
        self.assertEqual(result[0]["status"], "ERROR")
        self.assertIn("exactly one", result[0]["failure_reason"])

    def test_message_record_condition_filters_fixed_arguments(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            dump = {"sections": [{
                "schema": "zero.dump.messages.v1",
                "message_records": [{
                    "sequence": "0000000000000003",
                    "message": 0x100,
                    "source": 1,
                    "flags": 0,
                    "arg0": "0000000000000100",
                    "arg1": "0000000000001000",
                    "arg2": "0000000000000030",
                    "arg3": "0000000000000000",
                }],
            }]}
            result = conditions.evaluate(
                {"memory": {
                    "source": "terminal.dump", "parser": "message-record.v1",
                    "message": "BOOT_MEMORY_SUMMARY", "source_id": 1,
                    "arg1": 4096, "arg3": 0,
                    "match_policy": "equals", "match_data": 1,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
                decoded_dump=dump,
            )
        self.assertEqual(result[0]["status"], "PASS")
        self.assertEqual(result[0]["observed"]["message_id"], 0x100)
        self.assertEqual(result[0]["observed"]["sequences"], ["0000000000000003"])

    def test_message_record_condition_requires_strict_section(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = conditions.evaluate(
                {"memory": {
                    "source": "terminal.dump", "parser": "message-record.v1",
                    "message": "BOOT_MEMORY_SUMMARY",
                    "match_policy": "equals", "match_data": 1,
                }},
                log_path=Path(directory) / "missing.log", run_spec=None,
                decoded_dump={"sections": []},
            )
        self.assertEqual(result[0]["status"], "ERROR")
        self.assertIn("exactly one", result[0]["failure_reason"])


if __name__ == "__main__":
    unittest.main()
