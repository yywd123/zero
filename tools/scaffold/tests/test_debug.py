from __future__ import annotations

import argparse
import unittest

import common
import config
import debug


def arguments(**overrides: object) -> argparse.Namespace:
    values: dict[str, object] = {
        "accel": None,
        "cpu": None,
        "smp": None,
        "qemu_timeout": None,
    }
    values.update(overrides)
    return argparse.Namespace(**values)


class DebugRunSpecTests(unittest.TestCase):
    def test_resolves_and_records_typed_overrides(self) -> None:
        profile = config.debug_profile("qemu-topology-smp4")
        original = profile["run"]
        resolved, overrides = debug.resolve_run_spec(
            "qemu-topology-smp4", profile,
            arguments(accel="kvm", cpu="host", smp=8, qemu_timeout=45),
        )
        assert isinstance(original, dict)
        assert isinstance(resolved, dict)
        self.assertEqual(overrides, {
            "qemu_accel": "kvm",
            "qemu_cpu": "host",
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
        profile = config.debug_profile("qemu-topology-smp4")
        with self.assertRaisesRegex(config.ConfigError, "must be positive"):
            debug.resolve_run_spec(
                "qemu-topology-smp4", profile, arguments(smp=0),
            )
        with self.assertRaisesRegex(config.ConfigError, r"\[1, 256\]"):
            debug.resolve_run_spec(
                "qemu-topology-smp4", profile, arguments(smp=257),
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
        argv = ["./scaffold", "debug", "qemu-topology-smp8"]
        debug.append_run_overrides(argv, {
            "qemu_accel": "kvm",
            "qemu_cpu": "host,-vmx",
            "qemu_smp": 8,
            "qemu_timeout_seconds": 60,
        })
        self.assertEqual(argv, [
            "./scaffold", "debug", "qemu-topology-smp8",
            "--accel", "kvm", "--cpu", "host,-vmx",
            "--smp", "8", "--qemu-timeout", "60",
        ])


if __name__ == "__main__":
    unittest.main()
