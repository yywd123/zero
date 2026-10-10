from __future__ import annotations

import unittest
import copy
import tempfile
from pathlib import Path
from unittest import mock

import config
import checkers


class ConfigTests(unittest.TestCase):
    def test_external_quota_target_smp2_preserves_bundle_and_oracle(self) -> None:
        for parent in (
            "root-cap-quota-move", "root-cap-quota-target-bad",
            "root-cap-quota-target-bad-witness",
        ):
            original = config.debug_profile(parent)
            parallel = config.debug_profile(parent + "-smp2")
            original_environment = original["environment"]
            assert isinstance(original_environment, dict)
            self.assertEqual(parallel["environment"], dict(original_environment, ZERO_QEMU_SMP="2"))
            self.assertEqual(parallel["conditions"], original["conditions"])
            self.assertEqual(parallel["build"], original["build"])

    def test_external_endpoint_owner_exit_smp2_preserves_bundle_and_oracle(self) -> None:
        for parent in (
            "root-endpoint-owner-exit", "root-endpoint-owner-exit-bad",
            "root-endpoint-owner-exit-bad-witness",
        ):
            original = config.debug_profile(parent)
            parallel = config.debug_profile(parent + "-smp2")
            original_environment = original["environment"]
            assert isinstance(original_environment, dict)
            self.assertEqual(parallel["environment"], dict(original_environment, ZERO_QEMU_SMP="2"))
            self.assertEqual(parallel["conditions"], original["conditions"])
            self.assertEqual(parallel["build"], original["build"])

    def test_external_endpoint_wake_smp2_preserves_bundle_and_oracle(self) -> None:
        for parent in (
            "root-endpoint-wake", "root-endpoint-wake-bad", "root-endpoint-wake-bad-witness",
            "root-endpoint-cancel-bad", "root-endpoint-cancel-bad-witness",
        ):
            original = config.debug_profile(parent)
            parallel = config.debug_profile(parent + "-smp2")
            original_environment = original["environment"]
            assert isinstance(original_environment, dict)
            self.assertEqual(parallel["environment"], dict(original_environment, ZERO_QEMU_SMP="2"))
            self.assertEqual(parallel["conditions"], original["conditions"])
            self.assertEqual(parallel["build"], original["build"])

    def test_external_thread_context_smp2_preserves_bundle_and_oracle(self) -> None:
        for parent, child in (
            ("root-thread-context", "root-thread-context-smp2"),
            ("root-thread-context-bad", "root-thread-context-bad-smp2"),
            ("root-thread-context-bad-witness", "root-thread-context-bad-witness-smp2"),
        ):
            original = config.debug_profile(parent)
            parallel = config.debug_profile(child)
            original_environment = original["environment"]
            assert isinstance(original_environment, dict)
            expected_environment = dict(original_environment, ZERO_QEMU_SMP="2")
            self.assertEqual(parallel["environment"], expected_environment)
            self.assertEqual(parallel["conditions"], original["conditions"])
            self.assertEqual(parallel["build"], original["build"])

    def test_release_rejects_unknown_prerequisite(self) -> None:
        loaded = copy.deepcopy(config.load())
        loaded["release"]["milestone"]["steps"][0]["prerequisites"] = ["missing"]
        with mock.patch("config.load", return_value=loaded), self.assertRaisesRegex(
            config.ConfigError, "unknown prerequisite missing",
        ):
            config.release_profile("milestone")

    def test_release_rejects_prerequisite_cycle(self) -> None:
        loaded = copy.deepcopy(config.load())
        steps = loaded["release"]["milestone"]["steps"]
        steps[0]["prerequisites"] = [steps[1]["id"]]
        steps[1]["prerequisites"] = [steps[0]["id"]]
        with mock.patch("config.load", return_value=loaded), self.assertRaisesRegex(
            config.ConfigError, "prerequisite cycle",
        ):
            config.release_profile("milestone")

    def test_release_rejects_manual_firmware_owner(self) -> None:
        loaded = copy.deepcopy(config.load())
        release = loaded["release"]["milestone"]
        step = next(
            item for item in release["steps"] if item["id"] == "active-release"
        )
        step["execution_inputs"] = {
            "firmware": {
                "input_owner": "manual-workspace",
                "path": "output/manual/OVMF.fd",
                "consumer_role": "qemu-pflash-code",
            },
        }
        with mock.patch("config.load", return_value=loaded):
            with self.assertRaisesRegex(
                config.ConfigError, "closed Release firmware input",
            ):
                config.release_profile("milestone")
    def test_terminal_dump_condition_uses_match_policy_and_data(self) -> None:
        conditions = config._validate_conditions("example", {
            "panic": {
                "source": "terminal.dump",
                "parser": "terminal-dump.v1",
                "field": "envelope.reason",
                "match_policy": "equals",
                "match_data": "panic",
            },
        })
        self.assertEqual(conditions["panic"]["match_data"], "panic")

    def test_terminal_dump_condition_rejects_legacy_equals(self) -> None:
        with self.assertRaises(config.ConfigError):
            config._validate_conditions("example", {
                "panic": {
                    "source": "terminal.dump",
                    "parser": "terminal-dump.v1",
                    "assert": "reason == panic",
                    "field": "envelope.reason",
                    "equals": "panic",
                },
            })

    def test_dump_text_condition_requires_section_and_record(self) -> None:
        conditions = config._validate_conditions("example", {
            "ready": {
                "source": "terminal.dump",
                "parser": "dump-text.v1",
                "section": "zero.dump.ring.v1",
                "record": "zero: production init ready",
                "match_policy": "equals",
                "match_data": 1,
            },
        })
        self.assertEqual(conditions["ready"]["section"], "zero.dump.ring.v1")
        self.assertEqual(conditions["ready"]["record"], "zero: production init ready")

    def test_dump_text_record_match_policy_is_closed_and_typed(self) -> None:
        spec = {"source": "terminal.dump", "parser": "dump-text.v1",
                "section": "zero.dump.panic.v1", "record": "panic: example",
                "match_policy": "equals", "match_data": 1}
        for policy in ("exact", "contains"):
            config._validate_conditions("example", {"panic": dict(spec, record_match_policy=policy)})
        for policy in ("prefix", True, 1, None):
            with self.subTest(policy=policy), self.assertRaises(config.ConfigError):
                config._validate_conditions("example", {"panic": dict(spec, record_match_policy=policy)})

    def test_dump_text_condition_rejects_missing_fields(self) -> None:
        with self.assertRaises(config.ConfigError):
            config._validate_conditions("example", {
                "ready": {
                    "source": "terminal.dump",
                    "parser": "dump-text.v1",
                    "record": "x",
                    "match_policy": "equals",
                    "match_data": 1,
                },
            })

    def test_message_record_condition_accepts_typed_filters(self) -> None:
        conditions = config._validate_conditions("example", {
            "memory": {
                "source": "terminal.dump",
                "parser": "message-record.v1",
                "message": "BOOT_MEMORY_SUMMARY",
                "source_id": 1,
                "arg1": 4096,
                "arg3": 0,
                "match_policy": "equals",
                "match_data": 1,
            },
        })
        self.assertEqual(conditions["memory"]["message"], "BOOT_MEMORY_SUMMARY")
        self.assertEqual(conditions["memory"]["arg1"], 4096)

    def test_profiles_are_loaded_from_toml(self) -> None:
        build = config.build_profile("integration")
        debug = config.debug_profile("qemu-integration")
        check = config.check_profile("repository")
        resources = config.prepare_resources()
        self.assertEqual(set(resources), {"ovmf"})
        self.assertEqual(resources["ovmf"].identity.sha256,
                         "2a5cb47b67e043b2aa6df07a04ecf0c5a7bd849b9260fab8b0152d41a1f87c87")
        self.assertEqual(resources["ovmf"].identity.size, 4194304)
        self.assertEqual(resources["ovmf"].sources[0].kind, "https")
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
        self.assertEqual(debug["qemu_path"], "qemu-system-x86_64")
        self.assertEqual(
            debug["ovmf_path"],
            "output/scaffold-inputs/ovmf/OVMF_CODE_4M.fd",
        )
        release = config.release_profile("milestone")
        self.assertNotIn("ovmf_path", release)
        qemu_steps = [
            step for step in release["steps"]
            if step["kind"] == "production-smoke"
            or step["kind"] == "debug"
            and config.debug_profile(step["target_profile"])["kind"] != "host"
            or step["kind"] == "matrix"
            and config.debug_profile(
                config.matrix_profile(step["target_profile"])["profile"]
            )["kind"] != "host"
        ]
        self.assertTrue(qemu_steps)
        self.assertTrue(all(
            step["execution_inputs"]["firmware"] == {
                "input_owner": "release-readonly-prepared-resource",
                "resource": "ovmf",
                "consumer_role": "qemu-pflash-code",
            }
            for step in qemu_steps
        ))
        self.assertEqual(set(debug["conditions"]), {"payload_identity"})
        interactive = config.debug_profile("qemu-integration-auto-prepare")
        offline = config.debug_profile("qemu-integration-auto-prepare-offline")
        for auto in (interactive, offline):
            self.assertNotIn("ovmf_path", auto)
            self.assertEqual(auto["execution_inputs"]["firmware"], {
                "resource": "ovmf",
                "consumer_role": "qemu-pflash-code",
                "input_owner": "prepared-resource",
            })
        self.assertEqual(
            (interactive["prepare_policy"], interactive["network_policy"]),
            ("ensure", "allow-https"),
        )
        self.assertEqual(
            (offline["prepare_policy"], offline["network_policy"]),
            ("reuse", "deny"),
        )
        fatal = config.debug_profile("qemu-partial-ap-fatal-stop")
        self.assertEqual(fatal["backend"], "integration-qemu")
        self.assertEqual(fatal["run"]["inject"], ["ap-partial-start-fatal"])
        self.assertEqual(fatal["run"]["oracle_kind"], "fatal-stop")
        owner_nmi = config.debug_profile("qemu-fatal-owner-nmi")
        self.assertEqual(owner_nmi["run"]["inject"],
                         ["fatal-stop", "fatal-owner-nmi"])
        self.assertEqual(owner_nmi["run"]["fatal_trigger"],
                         "test: fatal owner NMI returned")
        self.assertEqual(config.debug_profile("qemu-release-fatal-owner-nmi")["build_mode"],
                         "release")
        uart_busy = config.debug_profile("qemu-fatal-uart-busy")
        self.assertEqual(uart_busy["run"]["inject"], ["fatal-uart-busy"])
        self.assertEqual(uart_busy["run"]["oracle_kind"], "fatal-uart-busy")
        self.assertEqual(uart_busy["run"]["qemu_timeout_seconds"], 30)
        self.assertEqual(config.debug_profile("qemu-release-fatal-uart-busy")["build_mode"],
                         "release")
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

    def test_uart_busy_oracle_requires_exact_injection(self) -> None:
        for inject in ([], ["fatal-stop"], ["fatal-uart-busy", "fatal-stop"]):
            with self.assertRaises(config.ConfigError):
                config.normalize_debug_run("invalid-uart", {
                    "oracle_kind": "fatal-uart-busy",
                    "inject": inject,
                })

    def test_terminal_parser_requires_terminal_source(self) -> None:
        with self.assertRaisesRegex(config.ConfigError, "source must be terminal.dump"):
            config._validate_conditions("test", {
                "terminal": {
                    "source": "serial.log", "parser": "terminal-dump.v1",
                    "field": "envelope.reason", "match_policy": "equals",
                    "match_data": "panic",
                },
            })

    def test_debug_run_rejects_unknown_and_removed_injections(self) -> None:
        for injection in ("unknown", "phase4-resource-child-quota"):
            with self.assertRaises(config.ConfigError):
                config.normalize_debug_run("invalid-injection", {
                    "inject": [injection],
                })

    def test_profile_identity_changes_with_profile(self) -> None:
        self.assertNotEqual(
            config.profile_identity("build", "integration"),
            config.profile_identity("build", "production-generic"),
        )

    def test_q35_production_profile_is_artifact_isolated(self) -> None:
        generic = config.build_profile("production-generic")
        device = config.build_profile("production-device-acceptance")
        self.assertEqual(device["make_vars"]["PRODUCTION_INIT_PROFILE"], "device-acceptance")
        roles = {item["role"] for item in device["artifacts"]}
        self.assertEqual(roles, {"symbols", "efi", "root-bundle"})
        self.assertNotIn("production-init", roles)
        self.assertNotEqual(
            config.profile_identity("build", "production-generic"),
            config.profile_identity("build", "production-device-acceptance"),
        )
        self.assertIn("release-artifacts", generic["release_validation"])

    def test_acceptance_completion_profiles_are_artifact_isolated(self) -> None:
        generic = config.build_profile("production-generic-acceptance")
        device = config.build_profile("production-device-acceptance-completion")
        self.assertEqual(generic["personality"], "production")
        self.assertEqual(generic["make_vars"]["ROOT_FIXTURE_EXIT_AFTER_READY"], "1")
        self.assertEqual(device["make_vars"]["ROOT_FIXTURE_EXIT_AFTER_READY"], "1")
        self.assertEqual(device["make_vars"]["PRODUCTION_INIT_PROFILE"], "device-acceptance")
        self.assertNotEqual(
            config.profile_identity("build", "production-generic"),
            config.profile_identity("build", "production-generic-acceptance"),
        )

    def test_production_failure_matrix_profiles_are_typed_and_isolated(self) -> None:
        expected = {
            "production-init-fail-smoke": ("production-generic-acceptance-init-fail", "init-fail"),
            "production-kernel-fatal-smoke": ("production-generic-acceptance-kernel-fatal", "kernel-fatal"),
            "production-com2-mismatch-smoke": ("production-device-acceptance-com2-mismatch", "com2-mismatch"),
            "production-qmp-unknown-smoke": ("production-generic-acceptance", "qmp-unknown"),
            "production-shipping-timeout": ("production-generic", "timeout"),
        }
        for profile_name, (build_name, outcome) in expected.items():
            profile = config.debug_profile(profile_name)
            self.assertEqual(profile["backend"], "production-efi-ready")
            self.assertEqual(profile["build"], build_name)
            self.assertEqual(profile["environment"]["ZERO_PRODUCTION_EXPECT"], outcome)
        self.assertEqual(
            config.build_profile("production-generic-acceptance-init-fail")
            ["make_vars"]["PRODUCTION_SMOKE_INJECT_MASK"], "1",
        )
        self.assertEqual(
            config.build_profile("production-generic-acceptance-kernel-fatal")
            ["make_vars"]["PRODUCTION_SMOKE_INJECT_MASK"], "2",
        )
        self.assertEqual(
            config.build_profile("production-device-acceptance-com2-mismatch")
            ["make_vars"]["PRODUCTION_SMOKE_INJECT_MASK"], "4",
        )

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
        self.assertEqual(debug["build"], "production-vtd-deny-all-acceptance")
        self.assertEqual(debug["environment"]["ZERO_PRODUCTION_REQUIRE_VTD_DENY_ALL"], "1")
        condition = debug["conditions"]["structured_vtd_active"]
        self.assertEqual(condition["parser"], "diagnostic-record.v1")
        self.assertEqual(condition["event"], "VTD_ACTIVE")

        reject = config.debug_profile("production-isolation-reject-smoke")
        self.assertEqual(reject["build"], "production-generic-acceptance")
        self.assertEqual(reject["environment"]["ZERO_PRODUCTION_EXPECT"], "isolation-reject")
        self.assertEqual(
            reject["conditions"]["rejection"]["record"],
            "panic: production init: stage=source-isolation errno=-95",
        )
        missing = config.debug_profile("production-isolation-reject-bundle-missing")
        self.assertEqual(
            missing["environment"]["ZERO_PRODUCTION_ROOT_BUNDLE_FIXTURE"], "missing",
        )
        with self.assertRaises(config.ConfigError):
            config.debug_profile("production-isolation-reject-smoke-forward-ovmf")

    def test_legacy_vtd_diagnostic_gate_is_suspended_not_weakened(self) -> None:
        release = config.release_profile("milestone")
        self.assertNotIn("production-release-vtd-deny-all-smoke",
                         [step.get("target_profile") for step in release["steps"]])
        self.assertTrue(any(item["id"] == "production-vtd-deny-all-release"
                            for item in release["excluded"]))
        debug = config.debug_profile("production-vtd-deny-all-smoke")
        self.assertIn("structured_vtd_active", debug["conditions"])
        self.assertIn("root_bundle_source_verified", debug["conditions"])

    def test_release_has_no_raw_command_steps(self) -> None:
        release = config.release_profile("milestone")
        self.assertNotIn("command", {step["kind"] for step in release["steps"]})
        self.assertEqual(
            [step["target_profile"] for step in release["steps"] if step["kind"] == "production-artifacts"],
            [
                "production-generic", "production-generic-acceptance",
                "production-device-acceptance", "production-device-acceptance-completion",
                "production-vtd-deny-all",
            ],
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
        profile = config.debug_profile("production-isolation-reject-smoke")
        self.assertEqual(profile["backend"], "production-efi-ready")
        self.assertEqual(profile["build"], "production-generic-acceptance")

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
        self.assertEqual(len(checks), 18)
        self.assertEqual(set(checks), set(checkers.REGISTRY))
        self.assertTrue({
            "check-integration-layout",
            "check-public-headers",
            "check-license-inventory",
            "check-scaffold",
        }.issubset(checks))
        self.assertTrue({
            "check-abi-namespace",
            "check-compile-commands",
            "check-script-boundary",
            "check-repository-layout",
            "check-scaffold-architecture",
            "check-active-device-integration-source",
            "check-production-profile-source",
            "check-production-oracle-conditions",
            "check-device-boundaries",
            "check-capability-escrow-source",
            "check-active-wait-operation-source",
        }.isdisjoint(checks))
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

    def test_concurrency_matrix_preserves_the_declared_serial_cases(self) -> None:
        matrix = config.matrix_profile("concurrency")
        self.assertEqual(matrix["profile"], "qemu-concurrency")
        self.assertEqual(matrix["parameters"]["seed"]["values"], [1, 4660, 3735928559])
        self.assertEqual(matrix["parameters"]["qemu_smp"]["values"], [1, 2, 4, 8])


if __name__ == "__main__":
    unittest.main()
