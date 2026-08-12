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
        self.assertEqual(set(debug["conditions"]), {"test_inventory", "payload_identity"})
        self.assertIn("check-capability-escrow-source", check["checks"])
        fatal = config.debug_profile("qemu-partial-ap-fatal-stop")
        self.assertEqual(fatal["backend"], "integration-qemu")
        self.assertEqual(fatal["run"]["inject"], ["ap-partial-start-fatal"])
        self.assertEqual(fatal["run"]["oracle_kind"], "fatal-stop")
        self.assertEqual(fatal["run"]["fatal_target_policy"], "fixed")
        release_clang = config.debug_profile("qemu-release-clang")
        self.assertEqual(release_clang["build_mode"], "release")
        self.assertEqual(release_clang["compiler"], "clang")
        self.assertEqual(config.debug_profile("qemu-topology-smp1")["run"]["qemu_smp"], 1)
        topology = config.debug_profile("qemu-topology")
        self.assertEqual(topology["run"]["qemu_accel"], "tcg")
        self.assertEqual(topology["run"]["qemu_cpu"], "max")
        self.assertEqual(topology["run"]["qemu_smp"], 2)
        self.assertEqual(
            config.matrix_profile("kvm-topology-no-vmx")["parameters"]["qemu_cpu"]["values"],
            ["host,-vmx"],
        )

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
        self.assertIn("release-artifacts", generic["release_validation"])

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

    def test_host_profiles_use_typed_backends(self) -> None:
        for profile, test in (
                ("host-registry-backend", "registry-backend"),
                ("host-registry-actor", "registry-actor"),
                ("host-supervisor-backend", "supervisor-backend")):
            self.assertEqual(
                config.debug_profile(profile)["backend"],
                f"host-{test}",
            )

    def test_production_debug_profiles_use_typed_backend(self) -> None:
        self.assertEqual(
            config.debug_profile("production-efi-ready-smoke")["backend"],
            "production-efi-ready",
        )

    def test_host_unittest_profiles_are_typed(self) -> None:
        profile = config.debug_profile("host-unittest-clang-release")
        self.assertEqual(profile["backend"], "host-unittest")
        self.assertEqual(profile["test_compiler"], "clang")
        self.assertEqual(profile["test_mode"], "release")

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

    def test_repository_check_profile_uses_checker_ids(self) -> None:
        checks = config.check_profile("repository")["checks"]
        self.assertEqual(len(checks), 26)
        self.assertTrue(all(isinstance(checker, str) and checker for checker in checks))
        self.assertFalse(any(str(checker).startswith("make") for checker in checks))

    def test_debug_conditions_are_inherited_and_overridden(self) -> None:
        profile = config.debug_profile("qemu-endpoint")
        conditions = profile["conditions"]
        self.assertEqual(set(conditions), {"test_inventory", "payload_identity", "endpoint_marker"})
        self.assertEqual(conditions["test_inventory"]["source"], "build.test-catalog")
        self.assertEqual(conditions["endpoint_marker"]["record"], "endpoint.complete")

    def test_condition_removal_uses_explicit_toml_table(self) -> None:
        merged = config._merge_condition_tables(
            {"inherited": {"source": "x", "parser": "y", "assert": "z"}},
            {"inherited": {"remove": True}},
            "child",
        )
        self.assertEqual(merged, {})

    def test_matrix_profile_is_typed_and_resolved(self) -> None:
        matrix = config.matrix_profile("topology-smp")
        self.assertEqual(matrix["profile"], "qemu-topology")
        self.assertEqual(matrix["parameters"]["qemu_smp"]["type"], "u16")


if __name__ == "__main__":
    unittest.main()
