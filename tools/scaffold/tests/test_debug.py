from __future__ import annotations

import argparse
import unittest

import common
import config
import debug
import catalog


def arguments(**overrides: object) -> argparse.Namespace:
    values: dict[str, object] = {
        "accel": None,
        "cpu": None,
        "smp": None,
        "qemu_timeout": None,
        "image_result": None,
        "launch_gdb_on_fault": False,
    }
    values.update(overrides)
    return argparse.Namespace(**values)


class DebugRunSpecTests(unittest.TestCase):
    def test_integration_run_spec_uses_discovered_catalog_count(self) -> None:
        profile = config.debug_profile("qemu-endpoint")
        resolved, _ = debug.resolve_run_spec("qemu-endpoint", profile, arguments(), discovered_count=2)
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["discovered_test_count"], 2)
        self.assertIsInstance(resolved["seed"], int)
        self.assertGreaterEqual(resolved["seed"], 0)

    def test_explicit_seed_is_preserved(self) -> None:
        profile = config.debug_profile("qemu-endpoint")
        resolved, _ = debug.resolve_run_spec(
            "qemu-endpoint", profile, arguments(seed=1234), discovered_count=2,
        )
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["seed"], 1234)

    def test_catalog_discovers_profile_specific_counts(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        endpoint = catalog.discover(common.REPO_ROOT, "endpoint-only")
        self.assertEqual(active.discovered_count, 51)
        self.assertEqual(endpoint.discovered_count, 2)
        self.assertNotEqual(active.identity, endpoint.identity)

    def test_build_result_catalog_entry_is_required_shape(self) -> None:
        active = catalog.discover(common.REPO_ROOT, "active")
        self.assertEqual(active.schema, "scaffold.test-catalog.v1")
        self.assertEqual(active.discovered_count, len(active.tests))

    def test_resolves_and_records_typed_overrides(self) -> None:
        profile = config.debug_profile("qemu-topology")
        original = profile["run"]
        resolved, overrides = debug.resolve_run_spec(
            "qemu-topology", profile,
            arguments(accel="kvm", cpu="max", smp=8, qemu_timeout=45),
        )
        assert isinstance(original, dict)
        assert isinstance(resolved, dict)
        self.assertEqual(overrides, {
            "qemu_accel": "kvm",
            "qemu_cpu": "max",
            "qemu_smp": 8,
            "qemu_timeout_seconds": 45,
        })
        self.assertEqual(resolved["qemu_accel"], "kvm")
        self.assertEqual(resolved["qemu_smp"], 8)
        self.assertEqual(original["qemu_smp"], 4)
        self.assertNotEqual(common.value_identity(original), common.value_identity(resolved))

    def test_fatal_target_count_follows_smp_override(self) -> None:
        profile = config.debug_profile("qemu-release-fatal-stop")
        resolved, _ = debug.resolve_run_spec(
            "qemu-release-fatal-stop", profile, arguments(smp=8),
        )
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["fatal_target_policy"], "all-remote")
        self.assertEqual(resolved["expected_fatal_targets"], 7)

    def test_rejects_overrides_for_non_integration_profile(self) -> None:
        profile = config.debug_profile("production-efi-ready-smoke")
        with self.assertRaisesRegex(config.ConfigError, "does not accept"):
            debug.resolve_run_spec(
                "production-efi-ready-smoke", profile, arguments(smp=8),
            )

    def test_rejects_invalid_override_after_resolution(self) -> None:
        profile = config.debug_profile("qemu-topology")
        with self.assertRaisesRegex(config.ConfigError, "must be positive"):
            debug.resolve_run_spec(
                "qemu-topology", profile, arguments(smp=0),
            )
        with self.assertRaisesRegex(config.ConfigError, r"\[1, 256\]"):
            debug.resolve_run_spec(
                "qemu-topology", profile, arguments(smp=257),
            )

    def test_rejects_impossible_fixed_fatal_target_count(self) -> None:
        profile = config.debug_profile("qemu-partial-ap-fatal-stop")
        with self.assertRaisesRegex(config.ConfigError, "fewer than qemu_smp"):
            debug.resolve_run_spec(
                "qemu-partial-ap-fatal-stop", profile, arguments(smp=1),
            )

    def test_host_identity_has_stable_top_level_shape(self) -> None:
        identity = common.host_identity()
        self.assertEqual(
            set(identity), {"system", "release", "machine", "cpu", "kvm_modules"},
        )

    def test_rerun_argv_preserves_explicit_overrides(self) -> None:
        argv = ["./scaffold", "debug", "qemu-topology"]
        debug.append_run_overrides(argv, {
            "qemu_accel": "kvm",
            "qemu_cpu": "max,-vmx",
            "qemu_smp": 8,
            "qemu_timeout_seconds": 60,
        })
        self.assertEqual(argv, [
            "./scaffold", "debug", "qemu-topology",
            "--accel", "kvm", "--cpu", "max,-vmx",
            "--smp", "8", "--qemu-timeout", "60",
        ])

    def test_resolves_runtime_test_overrides(self) -> None:
        profile = config.debug_profile("qemu-integration")
        resolved, overrides = debug.resolve_run_spec(
            "qemu-integration", profile,
            arguments(seed=9, iterations=3, inject="boundary,sched-commit"),
        )
        assert isinstance(resolved, dict)
        self.assertEqual(resolved["seed"], 9)
        self.assertEqual(resolved["iterations"], 3)
        self.assertEqual(resolved["inject"], ["boundary", "sched-commit"])
        self.assertEqual(overrides["inject"], ["boundary", "sched-commit"])

    def test_issued_diagnostic_intent_taints_unless_no_pass_outcome(self) -> None:
        issued = {"diagnostic_intent": {"status": "issued"}}
        self.assertTrue(debug._diagnostic_tainted(issued))
        not_issued = {"diagnostic_intent": {"status": "not-issued"}}
        self.assertFalse(debug._diagnostic_tainted(not_issued))
        self.assertFalse(debug._diagnostic_tainted(None))

    def test_declared_no_pass_diagnostic_outcome_is_not_tainted(self) -> None:
        capture = {
            "runner_receipt": {"expected_outcome": "deadline-nmi"},
            "diagnostic_intent": {"status": "issued"},
        }
        self.assertFalse(debug._diagnostic_tainted(capture))

    def test_unexpected_outcome_with_issued_intent_is_tainted(self) -> None:
        capture = {
            "runner_receipt": {"expected_outcome": "pass"},
            "diagnostic_intent": {"status": "issued"},
        }
        self.assertTrue(debug._diagnostic_tainted(capture))


if __name__ == "__main__":
    unittest.main()
