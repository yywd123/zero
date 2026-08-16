from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from checkers import CheckContext, run


class ProductionOracleConditionTests(unittest.TestCase):
    def _context(self) -> CheckContext:
        return CheckContext(Path(".").resolve(), 60)

    def _runner(self, extra: str = "") -> str:
        return (
            'MARKERS = {\n'
            '    "ready": "zero: production init ready",\n'
            '    "lifecycle": "zero: production lifecycle verified",\n'
            '}\n'
            '_validate_failure_dump(...)\n'
            '    "panic: production init exited: status=1 reason=1"\n'
            'required_vtd = ("guest.dmar parsed=1", '
            '"guest.iommu implementation=deny-all state=active", '
            '"guest.vtd_plan state=active")\n'
            + extra
        )

    def _scaffold(self, records: list[str]) -> str:
        lines = ["schema = \"scaffold.config.v1\""]
        for index, record in enumerate(records):
            lines.append(
                f"[debug.production-{index}-smoke.conditions.c{index}]\n"
                f"source = \"fatal.dump\"\n"
                f"parser = \"dump-text.v1\"\n"
                f"section = \"zero.dump.ring.v1\"\n"
                f"record = \"{record}\"\n"
                f"match_policy = \"greater-than\"\n"
                f"match_data = 0\n"
            )
        return "\n".join(lines)

    @mock.patch("checkers.tomllib.loads")
    @mock.patch("checkers.Path.read_text")
    def test_all_evidence_tokens_are_declared(self, read_text, loads) -> None:
        read_text.return_value = self._runner()
        loads.return_value = {
            "debug": {
                "production-0-smoke": {"conditions": {"c0": {
                    "parser": "dump-text.v1", "record": "zero: production init ready",
                }, "c1": {"record": "zero: production lifecycle verified"},
                "c2": {"record": "panic: production init exited: status=1 reason=1"},
                "c3": {"record": "guest.dmar parsed=1"},
                "c4": {"record": "guest.iommu implementation=deny-all state=active"},
                "c5": {"record": "guest.vtd_plan state=active"},
                "c6": {"record": "profile=generic"},
                "c7": {"record": "profile=device-acceptance"}}},
            },
        }
        result = run("check-production-oracle-conditions", self._context())
        self.assertEqual(result.status, "PASS")

    @mock.patch("checkers.tomllib.loads")
    @mock.patch("checkers.Path.read_text")
    def test_undeclared_evidence_token_fails(self, read_text, loads) -> None:
        read_text.return_value = self._runner(
            '    "guest.vtd_receipt state=active"\n')
        loads.return_value = {
            "debug": {"production-0-smoke": {"conditions": {"c0": {
                "parser": "dump-text.v1", "record": "zero: production init ready",
            }}}},
        }
        result = run("check-production-oracle-conditions", self._context())
        self.assertEqual(result.status, "FAIL")
        self.assertIn("guest.vtd_receipt state=active",
                      result.observed.get("undeclared", []))


if __name__ == "__main__":
    unittest.main()
