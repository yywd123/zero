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
                    "assert": "executed == discovered",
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
                        "assert": "executed == discovered",
                    },
                    "marker": {
                        "source": "serial.records", "parser": "text-records.v1",
                        "assert": "count == 1", "record": "endpoint.complete",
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
                {"unknown": {"source": "x", "parser": "not-built-in", "assert": "true"}},
                log_path=Path(directory) / "missing.log", run_spec=None,
            )
        self.assertEqual(result[0]["status"], "ERROR")
        self.assertIn("unsupported parser", result[0]["failure_reason"])


if __name__ == "__main__":
    unittest.main()
