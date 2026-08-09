from __future__ import annotations

import argparse
import json
import unittest

import plan


class PlanTests(unittest.TestCase):
    def test_debug_plan_has_build_dependency(self) -> None:
        argument = argparse.Namespace(transaction="debug", profile="qemu-integration")
        self.assertEqual(plan.run(argument), 0)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "debug-qemu-integration.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(value["schema"], "scaffold.plan.v1")
        self.assertEqual(value["nodes"][1]["depends_on"], ["build:integration"])

    def test_plan_does_not_execute_debug(self) -> None:
        argument = argparse.Namespace(transaction="debug", profile="production-efi-ready-smoke")
        self.assertEqual(plan.run(argument), 0)

    def test_image_plan_has_build_dependency(self) -> None:
        argument = argparse.Namespace(transaction="image", profile="qemu-integration")
        self.assertEqual(plan.run(argument), 0)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "image-qemu-integration.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(value["nodes"][1]["depends_on"], ["build:integration"])

    def test_check_plan_uses_registered_targets(self) -> None:
        argument = argparse.Namespace(transaction="check", profile="repository")
        self.assertEqual(plan.run(argument), 0)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "check-repository.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertIn("check:capability-escrow-source", {node["id"] for node in value["nodes"]})


if __name__ == "__main__":
    unittest.main()
