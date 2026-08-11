from __future__ import annotations

import unittest

import config


class ConfigTests(unittest.TestCase):
    def test_profiles_are_loaded_from_toml(self) -> None:
        build = config.build_profile("integration")
        debug = config.debug_profile("qemu-integration")
        check = config.check_profile("repository")
        self.assertEqual(build["personality"], "integration")
        self.assertEqual({item["role"] for item in build["artifacts"]}, {"symbols", "efi", "runtime-payload"})
        self.assertEqual(debug["build"], "integration")
        self.assertEqual(debug["build_policy"], "ensure")
        self.assertEqual(debug["run"]["iterations"], 16)
        self.assertEqual(debug["timeout_seconds"], 1800)
        self.assertIn("check-capability-escrow-source", check["targets"])
        fatal = config.debug_profile("qemu-partial-ap-fatal-stop")
        self.assertEqual(fatal["runner"], ["sh", "scripts/run-qemu-integration.sh"])
        self.assertEqual(fatal["run"]["inject_mask"], 128)
        self.assertEqual(fatal["run"]["oracle_kind"], "fatal-stop")
        self.assertEqual(fatal["run"]["fatal_target_policy"], "fixed")
        release_clang = config.debug_profile("qemu-release-clang")
        self.assertEqual(release_clang["build_mode"], "release")
        self.assertEqual(release_clang["compiler"], "clang")
        self.assertEqual(config.debug_profile("qemu-topology-smp1")["run"]["qemu_smp"], 1)
        kvm = config.debug_profile("qemu-kvm-host-smp8")
        self.assertEqual(kvm["run"]["qemu_accel"], "kvm")
        self.assertEqual(kvm["run"]["qemu_cpu"], "host")
        self.assertEqual(kvm["run"]["qemu_smp"], 8)

    def test_profile_identity_changes_with_profile(self) -> None:
        self.assertNotEqual(
            config.profile_identity("build", "integration"),
            config.profile_identity("build", "production-generic"),
        )

    def test_q35_production_profile_is_artifact_isolated(self) -> None:
        generic = config.build_profile("production-generic")
        q35 = config.build_profile("production-q35-acceptance")
        self.assertEqual(q35["make_vars"]["PRODUCTION_INIT_PROFILE"], "q35-acceptance")
        self.assertTrue(all("production-q35-acceptance" in item["path"] for item in q35["artifacts"]))
        self.assertNotEqual(
            config.profile_identity("build", "production-generic"),
            config.profile_identity("build", "production-q35-acceptance"),
        )
        self.assertIn("check-release-artifacts", generic["release_validation_targets"])

    def test_release_has_no_raw_command_steps(self) -> None:
        release = config.release_profile("milestone")
        self.assertNotIn("command", {step["kind"] for step in release["steps"]})
        self.assertEqual(
            [step["profile"] for step in release["steps"] if step["kind"] == "production-artifacts"],
            ["production-generic", "production-q35-acceptance"],
        )

    def test_host_debug_profile_has_no_build_dependency(self) -> None:
        profile = config.debug_profile("host-registry-backend")
        self.assertEqual(profile["kind"], "host")
        self.assertNotIn("build", profile)

    def test_build_identity_changes_with_mode_and_compiler(self) -> None:
        from build import identity_for
        self.assertNotEqual(identity_for("integration", "gcc", "debug"), identity_for("integration", "gcc", "release"))
        self.assertNotEqual(identity_for("integration", "gcc", "debug"), identity_for("integration", "clang", "debug"))

    def test_unknown_profile_lists_available_profiles(self) -> None:
        with self.assertRaisesRegex(
            config.ConfigError,
            r"unknown check profile: missing\navailable profiles:\n  repository",
        ):
            config.check_profile("missing")


if __name__ == "__main__":
    unittest.main()
