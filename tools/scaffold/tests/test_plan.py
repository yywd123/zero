from __future__ import annotations

import argparse
import contextlib
import io
import json
import unittest

import plan


class PlanTests(unittest.TestCase):
    def run_plan(self, argument: argparse.Namespace) -> str:
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(plan.run(argument), 0)
        return output.getvalue()

    def test_debug_plan_has_build_dependency(self) -> None:
        argument = argparse.Namespace(transaction="debug", profile="qemu-integration")
        self.assertIn('"transaction":"debug"', self.run_plan(argument))
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "debug-qemu-integration.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(value["schema"], "scaffold.plan.v1")
        self.assertEqual(value["nodes"][1]["depends_on"], ["build:integration"])

    def test_plan_does_not_execute_debug(self) -> None:
        argument = argparse.Namespace(transaction="debug", profile="production-efi-ready-smoke")
        self.run_plan(argument)

    def test_image_plan_has_build_dependency(self) -> None:
        argument = argparse.Namespace(transaction="image", profile="qemu-integration")
        self.run_plan(argument)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "image-qemu-integration.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(value["nodes"][1]["depends_on"], ["build:integration"])

    def test_check_plan_uses_registered_targets(self) -> None:
        argument = argparse.Namespace(transaction="check", profile="repository")
        self.run_plan(argument)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "check-repository.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertIn("check:capability-escrow-source", {node["id"] for node in value["nodes"]})

    def test_matrix_plan_expands_declared_instances(self) -> None:
        argument = argparse.Namespace(transaction="debug-matrix", profile="topology-smp")
        self.run_plan(argument)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "debug-matrix-topology-smp.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(value["nodes"][1]["instances"], [{"qemu_smp": 2}, {"qemu_smp": 4}, {"qemu_smp": 8}])


if __name__ == "__main__":
    unittest.main()
