from __future__ import annotations

import unittest
import tempfile
from pathlib import Path

import config


class ConfigTests(unittest.TestCase):
    def test_fatal_dump_condition_uses_match_policy_and_data(self) -> None:
        conditions = config._validate_conditions("example", {
            "panic": {
                "source": "fatal.dump",
                "parser": "fatal-dump.v1",
                "field": "reason.reason",
                "match_policy": "equals",
                "match_data": "panic",
            },
        })
        self.assertEqual(conditions["panic"]["match_data"], "panic")

    def test_fatal_dump_condition_rejects_legacy_equals(self) -> None:
        with self.assertRaises(config.ConfigError):
            config._validate_conditions("example", {
                "panic": {
                    "source": "fatal.dump",
                    "parser": "fatal-dump.v1",
                    "assert": "reason == panic",
                    "field": "reason.reason",
                    "equals": "panic",
                },
            })

    def test_profiles_are_loaded_from_toml(self) -> None:
        build = config.build_profile("integration")
        debug = config.debug_profile("qemu-integration")
        check = config.check_profile("repository")
        self.assertEqual(build["personality"], "integration")
        self.assertEqual({item["role"] for item in build["artifacts"]}, {"symbols", "efi", "runtime-payload"})
        validated = config.build_profile("integration-validated")
        self.assertEqual(validated["make_target"], "all")
        self.assertEqual(validated["validation"], ["integration-artifacts"])
        self.assertEqual(debug["build"], "integration")
        self.assertEqual(debug["build_policy"], "ensure")
        self.assertEqual(config.image_profile("qemu-integration")["debug_profile"], "qemu-integration")
        self.assertEqual(debug["run"]["test_profile"], "active")
        self.assertEqual(debug["run"]["iterations"], 16)
        self.assertEqual(debug["timeout_seconds"], 1800)
        self.assertEqual(set(debug["conditions"]), {"payload_identity"})
        self.assertIn("check-capability-escrow-source", check["checks"])
        fatal = config.debug_profile("qemu-partial-ap-fatal-stop")
        self.assertEqual(fatal["backend"], "integration-qemu")
        self.assertEqual(fatal["run"]["inject"], ["ap-partial-start-fatal"])
        self.assertEqual(fatal["run"]["oracle_kind"], "fatal-stop")
        self.assertEqual(fatal["run"]["fatal_target_policy"], "fixed")
        release_clang = config.debug_profile("qemu-release-clang")
        self.assertEqual(release_clang["build_mode"], "release")
        self.assertEqual(release_clang["compiler"], "clang")
        topology = config.debug_profile("qemu-topology")
        self.assertEqual(topology["run"]["qemu_accel"], "tcg")
        self.assertEqual(topology["run"]["qemu_cpu"], "max")
        self.assertEqual(topology["run"]["iterations"], 1)
        self.assertEqual(
            config.matrix_profile("topology")["parameters"]["qemu_cpu"]["values"],
            ["max", "max,-x2apic", "max,-vmx"],
        )

    def test_profile_identity_changes_with_profile(self) -> None:
        self.assertNotEqual(
            config.profile_identity("build", "integration"),
            config.profile_identity("build", "production-generic"),
        )

    def test_q35_production_profile_is_artifact_isolated(self) -> None:
        generic = config.build_profile("production-generic")
        device = config.build_profile("production-device-acceptance")
        self.assertEqual(device["make_vars"]["PRODUCTION_INIT_PROFILE"], "device-acceptance")
        self.assertTrue(all(item["path"].startswith("{object_dir}/") for item in device["artifacts"]))
        self.assertNotEqual(
            config.profile_identity("build", "production-generic"),
            config.profile_identity("build", "production-device-acceptance"),
        )
        self.assertIn("release-artifacts", generic["release_validation"])

    def test_vtd_deny_all_profile_is_artifact_isolated(self) -> None:
        generic = config.build_profile("production-generic")
        deny_all = config.build_profile("production-vtd-deny-all")
        self.assertNotIn("VTD_DENY_ALL_ACTIVATION", generic.get("make_vars", {}))
        self.assertEqual(deny_all["make_vars"]["VTD_DENY_ALL_ACTIVATION"], "1")
        self.assertNotEqual(
            config.profile_identity("build", "production-generic"),
            config.profile_identity("build", "production-vtd-deny-all"),
        )
        debug = config.debug_profile("production-vtd-deny-all-smoke")
        self.assertEqual(debug["build"], "production-vtd-deny-all")
        self.assertEqual(debug["environment"]["ZERO_PRODUCTION_REQUIRE_VTD_DENY_ALL"], "1")

    def test_release_has_no_raw_command_steps(self) -> None:
        release = config.release_profile("milestone")
        self.assertNotIn("command", {step["kind"] for step in release["steps"]})
        self.assertEqual(
            [step["target_profile"] for step in release["steps"] if step["kind"] == "production-artifacts"],
            ["production-generic", "production-device-acceptance"],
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
        profile = config.debug_profile("host-unittest")
        self.assertEqual(profile["backend"], "host-unittest")
        self.assertEqual(profile["test_compiler"], "gcc")
        self.assertEqual(profile["test_mode"], "debug")

    def test_host_unittest_matrix_has_two_dimensions(self) -> None:
        matrix = config.matrix_profile("host-unittest")
        self.assertEqual(matrix["failure_policy"], "fail-fast")
        self.assertEqual(
            list(matrix["parameters"]),
            ["test_compiler", "test_mode"],
        )

    def test_build_identity_changes_with_mode_and_compiler(self) -> None:
        from build import identity_for
        self.assertNotEqual(identity_for("integration", "gcc", "debug"), identity_for("integration", "gcc", "release"))
        self.assertNotEqual(identity_for("integration", "gcc", "debug"), identity_for("integration", "clang", "debug"))

    def test_generated_makefile_aggregates_declared_artifacts(self) -> None:
        from build import _write_makefile
        with tempfile.TemporaryDirectory() as directory:
            makefile = Path(directory) / "profile.mk"
            manifest = Path(directory) / "artifacts"
            metadata = Path(directory) / "metadata"
            _write_makefile(makefile, manifest, metadata, "all", [
                {"role": "efi", "path": "{object_dir}/zero.efi"},
                {"role": "runtime-payload", "path": "{object_dir}/ring3.bin"},
            ], ["lto"])
            content = makefile.read_text(encoding="utf-8")
        self.assertIn("scaffold-profile-artifacts: all", content)
        self.assertIn("$(OBJ_DIR)/zero.efi", content)
        self.assertIn("$(OBJ_DIR)/ring3.bin", content)
        self.assertIn("runtime-payload=$(OBJ_DIR)/ring3.bin", content)
        self.assertIn("$(CONFIG_STAMP)", content)
        self.assertIn("source_date_epoch=$(SOURCE_DATE_EPOCH)", content)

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

    def test_debug_conditions_are_inherited(self) -> None:
        profile = config.debug_profile("qemu-endpoint")
        conditions = profile["conditions"]
        self.assertEqual(set(conditions), {"payload_identity"})

    def test_condition_removal_uses_explicit_toml_table(self) -> None:
        merged = config._merge_condition_tables(
            {"inherited": {
                "source": "serial.records", "parser": "text-records.v1",
                "match_policy": "equals", "match_data": 1,
            }},
            {"inherited": {"remove": True}},
            "child",
        )
        self.assertEqual(merged, {})

    def test_matrix_profile_is_typed_and_resolved(self) -> None:
        matrix = config.matrix_profile("topology")
        self.assertEqual(matrix["failure_policy"], "fail-fast")
        self.assertEqual(matrix["profile"], "qemu-topology")
        self.assertEqual(matrix["parameters"]["qemu_smp"]["type"], "u16")
        self.assertEqual(matrix["parameters"]["qemu_smp"]["values"], [1, 2, 4, 8])
        self.assertEqual(matrix["exclude"], [{"qemu_accel": "tcg", "qemu_cpu": "max,-vmx"}])


if __name__ == "__main__":
    unittest.main()
