from __future__ import annotations

import argparse
import contextlib
import io
import json
import unittest

import plan
import matrix
import config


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
        argument = argparse.Namespace(transaction="debug", profile="production-isolation-reject-smoke")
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
        self.assertIn("check:integration-layout", {node["id"] for node in value["nodes"]})

    def test_matrix_plan_expands_declared_instances(self) -> None:
        argument = argparse.Namespace(transaction="debug-matrix", profile="topology")
        self.run_plan(argument)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "debug-matrix-topology.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        instances = value["nodes"][1]["instances"]
        self.assertEqual(len(instances), 20)
        self.assertNotIn(
            {"qemu_accel": "tcg", "qemu_cpu": "max,-vmx", "qemu_smp": 1},
            instances,
        )
        self.assertIn(
            {"qemu_accel": "kvm", "qemu_cpu": "max", "qemu_smp": 1},
            instances,
        )

    def test_matrix_plan_filters_factor_values(self) -> None:
        argument = argparse.Namespace(
            transaction="debug-matrix", profile="topology",
            filter=["qemu_accel=tcg", "qemu_cpu=max", "qemu_smp=1,8"],
        )
        self.run_plan(argument)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "debug-matrix-topology.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(value["nodes"][1]["instances"], [
            {"qemu_accel": "tcg", "qemu_cpu": "max", "qemu_smp": 1},
            {"qemu_accel": "tcg", "qemu_cpu": "max", "qemu_smp": 8},
        ])

    def test_matrix_filter_rejects_undeclared_values(self) -> None:
        with self.assertRaises(config.ConfigError):
            matrix._instances(config.matrix_profile("topology"), ["qemu_smp=3"])

    def test_matrix_filter_preserves_declared_value_containing_comma(self) -> None:
        instances = matrix._instances(
            config.matrix_profile("topology"),
            ["qemu_accel=kvm", "qemu_cpu=max,-vmx", "qemu_smp=8"],
        )
        self.assertEqual(instances, [{
            "qemu_accel": "kvm", "qemu_cpu": "max,-vmx", "qemu_smp": 8,
        }])

    def test_matrix_plan_uses_cartesian_product(self) -> None:
        argument = argparse.Namespace(transaction="debug-matrix", profile="host-unittest")
        self.run_plan(argument)
        from common import REPO_ROOT
        path = REPO_ROOT / "output" / "scaffold-plans" / "debug-matrix-host-unittest.json"
        value = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(value["nodes"][0]["instances"], [
            {"test_compiler": "gcc", "test_mode": "debug"},
            {"test_compiler": "gcc", "test_mode": "release"},
            {"test_compiler": "clang", "test_mode": "debug"},
            {"test_compiler": "clang", "test_mode": "release"},
        ])


if __name__ == "__main__":
    unittest.main()
