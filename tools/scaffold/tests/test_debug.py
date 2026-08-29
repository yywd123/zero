from __future__ import annotations

import argparse
import builtins
import contextlib
import dataclasses
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import common
import build_output
import config
import debug
import catalog
import prepare_model
import prepare_store
import prepare_transaction
import prepared_input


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
    def test_build_output_failure_publishes_terminal_error(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            discovered = mock.Mock(discovered_count=1)
            with mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="build-output-error"), \
                    mock.patch("debug.catalog.discover", return_value=discovered), \
                    mock.patch.object(Path, "is_file", return_value=True), \
                    mock.patch(
                        "debug._build_result_is_reusable",
                        side_effect=build_output.BuildOutputError("unsafe consumer lock"),
                    ), \
                    mock.patch("debug.common.print_result_path"):
                status = debug.run(arguments(
                    profile="qemu-integration", output="quiet", build_policy="reuse",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["status"], "ERROR")
        self.assertIn("unsafe consumer lock", manifest["build_output_error"])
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

    def test_rerun_argv_preserves_prepare_overrides_in_source_order(self) -> None:
        argv = ["./scaffold", "debug", "qemu-integration-auto-prepare"]
        debug.append_prepare_overrides(argv, arguments(
            network_policy="deny",
            add_source=[
                "ovmf=project:cache/first.fd",
                "ovmf=file:///tmp/second.fd",
            ],
        ))
        self.assertEqual(argv[-6:], [
            "--network-policy", "deny",
            "--add-source", "ovmf=project:cache/first.fd",
            "--add-source", "ovmf=file:///tmp/second.fd",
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


class DebugAutoPrepareTests(unittest.TestCase):
    @staticmethod
    def _minimal_auto_profile() -> dict[str, object]:
        return {
            "kind": "host",
            "backend": "host-unittest",
            "compiler": "gcc",
            "build_mode": "debug",
            "build": "",
            "build_policy": "ensure",
            "timeout_seconds": 1,
            "prepare_policy": "ensure",
            "network_policy": "allow-https",
            "execution_inputs": {
                "firmware": {
                    "input_owner": "prepared-resource",
                    "resource": "ovmf",
                    "consumer_role": "qemu-pflash-code",
                },
            },
        }

    def _run_auto_prepare_failure(
        self, failure: BaseException,
    ) -> tuple[int, dict[str, object], prepare_transaction.ResolvedPreparePlan]:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        plan = debug._resolve_auto_prepare_plan(profile_name, profile)
        assert plan is not None
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("debug.config.debug_profile",
                            return_value=self._minimal_auto_profile()), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="auto-terminal"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug._resolve_auto_prepare_plan", return_value=plan), \
                    mock.patch("debug._execute_auto_prepare", side_effect=failure), \
                    mock.patch("debug.common.print_result_path"):
                status = debug.run(arguments(profile=profile_name, output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        return status, manifest, plan

    def test_interactive_overrides_prepend_sources_and_change_plan_identity(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        default = debug._resolve_auto_prepare_plan(profile_name, profile)
        overridden = debug._resolve_auto_prepare_plan(
            profile_name, profile, "deny", [
                "ovmf=project:cache/first.fd",
                "ovmf=file:///tmp/second.fd",
            ],
        )
        assert default is not None and overridden is not None
        self.assertEqual(overridden.network_policy, "deny")
        self.assertEqual(
            [source.locator for source in overridden.sources[:2]],
            ["project:cache/first.fd", "file:///tmp/second.fd"],
        )
        self.assertNotEqual(default.identity, overridden.identity)

    def test_noninteractive_profiles_reject_prepare_overrides(self) -> None:
        for profile_name in (
            "qemu-integration", "qemu-integration-auto-prepare-offline",
            "host-unittest",
        ):
            with self.subTest(profile=profile_name), self.assertRaisesRegex(
                config.ConfigError, "does not accept Prepare overrides",
            ):
                debug._resolve_auto_prepare_plan(
                    profile_name, config.debug_profile(profile_name), "deny", [],
                )

    def test_manual_override_is_rejected_before_result_initialization(self) -> None:
        with mock.patch("debug.common.make_result_dir") as make_result_dir, \
                mock.patch("debug.catalog.discover") as discover:
            status = debug.run(arguments(
                profile="qemu-integration", network_policy="deny", add_source=[],
            ))
        self.assertEqual(status, 1)
        make_result_dir.assert_not_called()
        discover.assert_not_called()

    def test_interactive_rejects_wrong_resource_selector(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        with self.assertRaisesRegex(config.ConfigError, "must use ovmf"):
            debug._resolve_auto_prepare_plan(
                profile_name, config.debug_profile(profile_name), None,
                ["other=project:cache/OVMF.fd"],
            )

    def _run_auto_prepare_after_handoff(
        self, failure_site: str | None,
    ) -> tuple[int | None, mock.Mock, mock.Mock, dict[str, object] | None]:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.record_identity = "a" * 64
        typed.close.side_effect = prepared_input.PreparedInputError("injected close") \
            if failure_site is not None else None
        backend = mock.Mock(return_value=common.CommandResult(["runner"], 0, 0.1, False))

        class BrokenEnvironmentKeys:
            def __iter__(self):
                raise RuntimeError("environment construction failed")

        def write_json(_path: Path, value: object) -> None:
            if failure_site == "manifest" and isinstance(value, dict):
                terminal = value.get("prepare_terminal")
                if isinstance(terminal, dict) and terminal.get("kind") == "RESULT":
                    raise RuntimeError("manifest write failed")
            real_write_json(_path, value)

        print_effect = RuntimeError("print failed") if failure_site == "print" else None
        real_write_json = common.write_json
        with tempfile.TemporaryDirectory(dir=common.REPO_ROOT / "output") as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("debug.config.debug_profile",
                            return_value=self._minimal_auto_profile()), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="auto-ownership"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.common.write_json", side_effect=write_json), \
                    mock.patch("debug.common.print_result_path"), \
                    mock.patch("debug._resolve_auto_prepare_plan", return_value=plan), \
                    mock.patch("debug._execute_auto_prepare", return_value=(result, typed)), \
                    mock.patch("debug._run_backend", backend), \
                    mock.patch("debug._finalize_evidence", return_value=None), \
                    mock.patch("debug.conditions.evaluate", return_value=[]), \
                    mock.patch(
                        "debug.DEBUG_ENV_KEYS",
                        BrokenEnvironmentKeys() if failure_site == "environment"
                        else debug.DEBUG_ENV_KEYS,
                    ), mock.patch("builtins.print", side_effect=print_effect):
                if failure_site is None:
                    status = debug.run(arguments(profile=profile_name, output="quiet"))
                    manifest = json.loads((result_dir / "manifest.json").read_text())
                    return status, typed, backend, manifest
                with self.assertRaisesRegex(RuntimeError, failure_site):
                    debug.run(arguments(profile=profile_name, output="quiet"))
        return None, typed, backend, None

    def test_auto_prepare_interrupts_publish_frozen_terminal(self) -> None:
        late_interrupt = KeyboardInterrupt()
        late_interrupt.__context__ = prepare_transaction.PrepareInterrupted(
            "HOST_TERMINATION",
        )
        cases = (
            (prepare_transaction.PrepareInterrupted("HOST_TERMINATION"),
             "HOST_TERMINATION"),
            (common.HostTerminationInterrupt(), "HOST_TERMINATION"),
            (KeyboardInterrupt(), "USER_INTERRUPT"),
            (late_interrupt, "HOST_TERMINATION"),
        )
        for failure, reason in cases:
            with self.subTest(reason=reason):
                status, manifest, plan = self._run_auto_prepare_failure(failure)
                self.assertEqual(status, 130)
                self.assertEqual(manifest["status"], "INTERRUPTED")
                self.assertEqual(manifest["initial_signal"], "host-signal")
                self.assertEqual(manifest["prepare_terminal"], {
                    "kind": "INTERRUPTED",
                    "plan_identity": plan.identity,
                    "result_identity": None,
                    "reason": reason,
                    "cas_postcondition": "REVALIDATION_REQUIRED",
                })

    def test_auto_prepare_effect_failures_publish_exact_closed_reason(self) -> None:
        cases = (
            (prepare_store.PrepareStoreInitError("init"),
             "NOT_STARTED", "STORE_INIT_FAILED", "UNOBSERVED"),
            (prepare_store.PrepareLockUnavailable("lock"),
             "NOT_STARTED", "LOCK_UNAVAILABLE", "UNOBSERVED"),
            (prepare_store.PrepareStoreInvalid("store"),
             "NOT_STARTED", "STORE_INVALID", "UNOBSERVED"),
            (debug.PrepareResultPublicationError("records"),
             "RESULT_ERROR", "RESULT_PUBLICATION_FAILED", "REVALIDATION_REQUIRED"),
            (prepare_store.PrepareStagingCleanupError("cleanup"),
             "RESULT_ERROR", "STAGING_CLEANUP_FAILED", "REVALIDATION_REQUIRED"),
            (prepare_transaction.PrepareInterruptQuiesceError("quiesce"),
             "RESULT_ERROR", "INTERRUPT_QUIESCE_FAILED", "REVALIDATION_REQUIRED"),
            (prepare_store.PrepareUnlockError("unlock"),
             "RESULT_ERROR", "UNLOCK_FAILED", "REVALIDATION_REQUIRED"),
        )
        for failure, kind, reason, postcondition in cases:
            with self.subTest(reason=reason):
                status, manifest, plan = self._run_auto_prepare_failure(failure)
                self.assertEqual(status, 1)
                self.assertEqual(manifest["status"], "ERROR")
                self.assertEqual(manifest["prepare_terminal"], {
                    "kind": kind,
                    "plan_identity": plan.identity,
                    "result_identity": None,
                    "reason": reason,
                    "cas_postcondition": postcondition,
                })

    def test_auto_prepare_real_store_error_is_not_forged_as_result_publication(self) -> None:
        status, manifest, _plan = self._run_auto_prepare_failure(
            prepare_store.PreparePublicationError("CAS write failed"),
        )
        self.assertEqual(status, 1)
        self.assertEqual(manifest["status"], "ERROR")
        self.assertIsNone(manifest["prepare_terminal"])
        self.assertNotEqual(
            manifest.get("prepare_terminal"),
            {"reason": "RESULT_PUBLICATION_FAILED"},
        )

    def test_auto_ensure_cas_symlink_publishes_result_and_never_runs_consumer(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = self._minimal_auto_profile()
        resource = config.prepare_resources()["ovmf"]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"
            result_dir.mkdir()
            managed = prepare_store.PrepareStore(root).ensure_resource(
                "ovmf", prepare_model.encode_resource_identity(resource.identity),
            )
            managed.object_path.symlink_to(root / "outside.fd")
            with mock.patch("debug.config.debug_profile", return_value=profile), \
                    mock.patch("debug.config.prepare_resources",
                               return_value={"ovmf": resource}), \
                    mock.patch("debug.common.REPO_ROOT", root), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="cas-symlink"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.common.print_result_path"), \
                    mock.patch("debug._run_backend") as backend:
                status = debug.run(arguments(profile=profile_name, output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
            result = json.loads((result_dir / "result.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["prepare_terminal"]["kind"], "RESULT")
        self.assertEqual(result["resolution"], "PUBLICATION_ERROR")
        self.assertFalse(result["consumer_allowed"])
        backend.assert_not_called()

    def test_auto_prepared_input_closes_on_pre_backend_failures(self) -> None:
        for failure_site in ("manifest", "environment", "print"):
            with self.subTest(failure_site=failure_site):
                status, typed, backend, _manifest = self._run_auto_prepare_after_handoff(
                    failure_site,
                )
                self.assertIsNone(status)
                typed.close.assert_called_once_with()
                backend.assert_not_called()

    def test_auto_prepared_input_closes_once_after_normal_backend(self) -> None:
        status, typed, backend, manifest = self._run_auto_prepare_after_handoff(None)
        self.assertEqual(status, 0)
        typed.close.assert_called_once_with()
        backend.assert_called_once()
        assert manifest is not None
        self.assertNotIn("prepared_input_cleanup_error", manifest)

    def test_backend_terminal_survives_prepared_input_cleanup_failure(self) -> None:
        for exit_code in (0, 9):
            with self.subTest(exit_code=exit_code):
                profile_name = "qemu-integration-auto-prepare"
                plan = debug._resolve_auto_prepare_plan(
                    profile_name, config.debug_profile(profile_name),
                )
                assert plan is not None
                result = prepare_transaction._make_result(
                    plan, "REUSED", {"kind": "CAS"}, False,
                    "EXACT", (), Path("object"),
                )
                typed = mock.Mock(spec=prepared_input.PreparedInput)
                typed.record_identity = "a" * 64
                typed.close.side_effect = prepared_input.PreparedInputError("injected close")
                command_result = common.CommandResult(["runner"], exit_code, 0.25, False)
                capture = {"runner_timed_out": False, "runner_receipt": {}}
                with tempfile.TemporaryDirectory(
                    dir=common.REPO_ROOT / "output",
                ) as directory:
                    result_dir = Path(directory) / "result"
                    result_dir.mkdir()
                    with mock.patch("debug.config.debug_profile",
                                    return_value=self._minimal_auto_profile()), \
                            mock.patch("debug.common.make_result_dir",
                                       return_value=result_dir), \
                            mock.patch("debug.common.new_run_id",
                                       return_value="cleanup-terminal"), \
                            mock.patch("debug.common.git_identity", return_value={}), \
                            mock.patch("debug.common.print_result_path"), \
                            mock.patch("debug._resolve_auto_prepare_plan",
                                       return_value=plan), \
                            mock.patch("debug._execute_auto_prepare",
                                       return_value=(result, typed)), \
                            mock.patch("debug._run_backend",
                                       return_value=command_result), \
                            mock.patch("debug._finalize_evidence",
                                       return_value=capture) as finalize, \
                            mock.patch("debug.conditions.evaluate",
                                       return_value=[]) as evaluate:
                        status = debug.run(arguments(profile=profile_name, output="quiet"))
                    manifest = json.loads((result_dir / "manifest.json").read_text())
                self.assertEqual(status, 1)
                self.assertEqual(manifest["status"], "ERROR")
                self.assertEqual(manifest["exit_code"], exit_code)
                self.assertEqual(manifest["capture"], capture)
                self.assertEqual(manifest["prepared_input_cleanup_error"], {
                    "type": "PreparedInputError",
                    "message": "injected close",
                })
                self.assertNotIn("launch_error", manifest)
                finalize.assert_called_once()
                evaluate.assert_called_once()

    def test_backend_exception_remains_primary_after_cleanup_failure(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.record_identity = "a" * 64
        typed.close.side_effect = prepared_input.PreparedInputError("injected close")
        with tempfile.TemporaryDirectory(dir=common.REPO_ROOT / "output") as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("debug.config.debug_profile",
                            return_value=self._minimal_auto_profile()), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="backend-primary"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.common.print_result_path"), \
                    mock.patch("debug._resolve_auto_prepare_plan", return_value=plan), \
                    mock.patch("debug._execute_auto_prepare", return_value=(result, typed)), \
                    mock.patch("debug._run_backend", side_effect=RuntimeError("backend failed")), \
                    mock.patch("debug._finalize_evidence") as finalize:
                status = debug.run(arguments(profile=profile_name, output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["launch_error"], "backend failed")
        self.assertNotIn("prepared_input_cleanup_error", manifest)
        finalize.assert_not_called()
        typed.close.assert_called_once_with()

    def test_running_manifest_exists_before_build_effect(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result_dir = root / "result"

            def make_result_dir(_kind: str, _run_id: str) -> Path:
                result_dir.mkdir()
                return result_dir

            def fail_build(_arguments: argparse.Namespace) -> int:
                manifest = json.loads((result_dir / "manifest.json").read_text())
                self.assertEqual(manifest["status"], "RUNNING")
                self.assertIsNone(manifest["prepare_terminal"])
                return 7

            with mock.patch("debug.common.make_result_dir", side_effect=make_result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="debug-test"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.build.run", side_effect=fail_build):
                status = debug.run(arguments(
                    profile="qemu-integration-auto-prepare", output="quiet",
                    build_policy="ensure",
                ))
            self.assertEqual(status, 7)

    def test_manual_profile_does_not_resolve_prepare(self) -> None:
        profile = config.debug_profile("qemu-integration")
        with mock.patch("debug.config.prepare_resources") as resources, \
                mock.patch.object(prepare_transaction, "resolve_prepare_plan") as resolve:
            self.assertIsNone(debug._resolve_auto_prepare_plan(
                "qemu-integration", profile,
            ))
        resources.assert_not_called()
        resolve.assert_not_called()

    def test_manual_running_manifest_has_no_auto_fields(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"

            def make_result_dir(_kind: str, _run_id: str) -> Path:
                result_dir.mkdir()
                return result_dir

            def fail_build(_arguments: argparse.Namespace) -> int:
                manifest = json.loads((result_dir / "manifest.json").read_text())
                self.assertNotIn("prepare_terminal", manifest)
                self.assertNotIn("prepared_input_edge", manifest)
                return 3

            with mock.patch("debug.common.make_result_dir", side_effect=make_result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="manual-debug-test"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.build.run", side_effect=fail_build), \
                    mock.patch("debug._execute_auto_prepare") as execute_prepare:
                status = debug.run(arguments(
                    profile="qemu-integration", output="quiet", build_policy="ensure",
                ))
            self.assertEqual(status, 3)
            execute_prepare.assert_not_called()

    def test_offline_unsatisfied_does_not_initialize_or_prepare_input(self) -> None:
        profile = config.debug_profile("qemu-integration-auto-prepare-offline")
        plan = debug._resolve_auto_prepare_plan(
            "qemu-integration-auto-prepare-offline", profile,
        )
        assert plan is not None

        class MissingResource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self.assertFalse(exclusive)
                yield

            def open_object_locked(self) -> int:
                raise FileNotFoundError

            def assertFalse(self, value: bool) -> None:
                self_test.assertFalse(value)

        class ReadOnlyStore:
            repository_anchor = (
                common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino,
            )

            def reuse_resource(self, _name: str, _identity: str) -> MissingResource:
                return MissingResource()

            def ensure_resource(self, _name: str, _identity: str) -> object:
                raise AssertionError("offline reuse initialized the Prepare store")

        self_test = self
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=ReadOnlyStore()), \
                mock.patch.object(prepared_input, "prepare_file_v1") as prepare_file:
            result, prepared = debug._execute_auto_prepare(plan, Path(directory))
        self.assertEqual(result.resolution, "UNSATISFIED")
        self.assertFalse(result.network_attempted)
        self.assertIsNone(prepared)
        prepare_file.assert_not_called()

    def test_publisher_precedes_shared_lock_and_typed_handoff(self) -> None:
        profile = config.debug_profile("qemu-integration-auto-prepare")
        plan = debug._resolve_auto_prepare_plan(
            "qemu-integration-auto-prepare", profile,
        )
        assert plan is not None
        events: list[str] = []

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                events.append("shared-lock")
                yield

            def open_object_locked(self) -> int:
                events.append("open-cas")
                return os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        class Store:
            repository_anchor = (
                common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino,
            )

            def reuse_resource(self, _name: str, _identity: str) -> Resource:
                events.append("reopen-resource")
                return Resource()

        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )

        def execute(
            _plan: prepare_transaction.ResolvedPreparePlan,
            _store: object,
            *, project_root_fd: int,
            result_publisher: object,
        ) -> prepare_transaction.PrepareResult:
            self.assertGreaterEqual(project_root_fd, 0)
            events.append("execute")
            assert callable(result_publisher)
            result_publisher(plan, result)
            events.append("published")
            return result

        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.record_identity = "a" * 64
        self_test = self
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=Store()), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan", side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", return_value=typed) as prepare_file:
            published, observed = debug._execute_auto_prepare(plan, Path(directory))
        self.assertIs(published, result)
        self.assertIs(observed, typed)
        self.assertEqual(events, [
            "execute", "published", "reopen-resource", "shared-lock", "open-cas",
        ])
        self.assertIsInstance(prepare_file.call_args.args[1], type(plan.resource_spec.identity))

    def test_result_record_write_interrupt_is_publication_failure(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        plan = debug._resolve_auto_prepare_plan(profile_name, profile)
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        metadata = common.REPO_ROOT.stat()
        store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch("debug._write_prepare_record", side_effect=KeyboardInterrupt):
            with self.assertRaises(debug.PrepareResultPublicationError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIsInstance(raised.exception.__cause__, KeyboardInterrupt)

    def test_sealed_input_creation_failure_carries_durable_result(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                yield

            def open_object_locked(self) -> int:
                return os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        store = mock.Mock(
            repository_anchor=(common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino),
        )
        store.reuse_resource.return_value = Resource()
        self_test = self

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        failure = prepared_input.PreparedInputError("injected sealed creation failure")
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", side_effect=failure):
            with self.assertRaises(debug.AutoPrepareHandoffError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIs(raised.exception.result, result)
        self.assertIs(raised.exception.__cause__, failure)

    def test_post_result_handoff_failure_preserves_result_terminal_without_edge(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        cause = prepared_input.PreparedInputError("injected sealed creation failure")
        failure = debug.AutoPrepareHandoffError(result)
        failure.__cause__ = cause
        status, manifest, observed_plan = self._run_auto_prepare_failure(failure)
        self.assertEqual(status, 1)
        self.assertEqual(manifest["status"], "ERROR")
        self.assertEqual(manifest["prepare_terminal"], {
            "kind": "RESULT",
            "plan_identity": observed_plan.identity,
            "result_identity": result.identity,
            "reason": None,
            "cas_postcondition": "EXACT",
        })
        self.assertEqual(manifest["prepare_handoff_error"], {
            "type": "PreparedInputError",
            "message": "injected sealed creation failure",
        })
        self.assertIsNone(manifest["prepared_input_edge"])

    def test_auto_prepare_readback_is_bounded_before_decode(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "plan.json"
            path.write_bytes(b"{" + b" " * prepare_transaction.MAX_RECORD_BYTES)
            with mock.patch.object(
                Path, "read_bytes", side_effect=AssertionError("unbounded read used"),
            ), mock.patch.object(
                prepare_transaction, "parse_canonical_record",
                side_effect=AssertionError("oversized bytes reached decoder"),
            ), self.assertRaisesRegex(
                prepare_transaction.PrepareTransactionError, "exceeds 16384",
            ):
                debug._read_prepare_record(path, prepare_transaction)

    def test_auto_publisher_rejects_mismatched_result_diagnostics_pair(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "ACQUISITION_FAILED", None, False,
            "NO_EXACT_OBJECT_PUBLISHED", (), None,
        )
        inconsistent = prepare_transaction.PrepareDiagnostics(plan.identity, (
            prepare_transaction.DiagnosticAttempt(
                0, plan.sources[0].kind, "HASH_MISMATCH",
                plan.resource_spec.identity.size, "1" * 64, None,
            ),
        ))
        result = dataclasses.replace(result, diagnostics=inconsistent)
        metadata = common.REPO_ROOT.stat()
        store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute):
            with self.assertRaises(debug.PrepareResultPublicationError):
                debug._execute_auto_prepare(plan, Path(directory))

    def test_typed_input_closes_if_shared_lock_exit_fails(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                yield
                raise prepare_store.PrepareUnlockError("injected unlock")

            def open_object_locked(self) -> int:
                return os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        store = mock.Mock(
            repository_anchor=(common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino),
        )
        store.reuse_resource.return_value = Resource()
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        typed.close.side_effect = prepared_input.PreparedInputError("injected close")
        self_test = self

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", return_value=typed):
            with self.assertRaises(debug.AutoPrepareHandoffError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIsInstance(raised.exception.__cause__, prepare_store.PrepareUnlockError)
        typed.close.assert_called_once_with()

    def test_typed_input_closes_if_source_close_fails(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        source_fd = os.open(__file__, os.O_RDONLY | os.O_CLOEXEC)

        class Resource:
            @contextlib.contextmanager
            def lock(self, *, exclusive: bool):
                self_test.assertFalse(exclusive)
                yield

            def open_object_locked(self) -> int:
                return source_fd

        store = mock.Mock(
            repository_anchor=(common.REPO_ROOT.stat().st_dev, common.REPO_ROOT.stat().st_ino),
        )
        store.reuse_resource.return_value = Resource()
        typed = mock.Mock(spec=prepared_input.PreparedInput)
        self_test = self
        real_close = os.close

        def close(descriptor: int) -> None:
            if descriptor == source_fd:
                real_close(descriptor)
                raise OSError("injected source close")
            real_close(descriptor)

        def execute(_plan: object, _store: object, **kwargs: object
                    ) -> prepare_transaction.PrepareResult:
            publisher = kwargs["result_publisher"]
            assert callable(publisher)
            publisher(plan, result)
            return result

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch.object(prepare_transaction, "execute_prepare_plan",
                                  side_effect=execute), \
                mock.patch.object(prepared_input, "prepare_file_v1", return_value=typed), \
                mock.patch("debug.os.close", side_effect=close):
            with self.assertRaises(debug.AutoPrepareHandoffError) as raised:
                debug._execute_auto_prepare(plan, Path(directory))
        self.assertIsInstance(raised.exception.__cause__, prepare_store.PrepareUnlockError)
        typed.close.assert_called_once_with()

    def test_auto_project_descriptor_closes_when_fstat_fails(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        plan = debug._resolve_auto_prepare_plan(
            profile_name, config.debug_profile(profile_name),
        )
        assert plan is not None
        metadata = common.REPO_ROOT.stat()
        store = mock.Mock(repository_anchor=(metadata.st_dev, metadata.st_ino))
        project_fd = os.open(
            common.REPO_ROOT, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC,
        )
        real_close = os.close

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(prepare_store, "PrepareStore", return_value=store), \
                mock.patch("debug.os.open", return_value=project_fd), \
                mock.patch("debug.os.close", wraps=real_close) as close_fd, \
                mock.patch("debug.os.fstat", side_effect=OSError("injected")):
            with self.assertRaises(OSError):
                debug._execute_auto_prepare(plan, Path(directory))
        close_fd.assert_any_call(project_fd)

    def test_backend_receives_typed_prepared_input_without_manual_path(self) -> None:
        profile = config.debug_profile("qemu-integration-auto-prepare")
        typed = object.__new__(prepared_input.PreparedInput)
        command_result = common.CommandResult(["runner"], 0, 0.1, False)
        with mock.patch("debug.integration_runner.run_internal", return_value=command_result) as runner:
            observed = debug._run_backend(
                "integration-qemu", profile,
                {"discovered_test_count": 1}, ["internal"], Path("debug.log"),
                "quiet", {}, Path("esp"), Path("zero.efi"), Path("zero.sym"), typed,
            )
        self.assertIs(observed, command_result)
        self.assertIsNone(runner.call_args.kwargs["ovmf"])
        self.assertIs(runner.call_args.kwargs["prepared_firmware"], typed)

    def test_production_backend_receives_typed_input_without_manual_path(self) -> None:
        profile = config.debug_profile("production-efi-ready-smoke")
        typed = object.__new__(prepared_input.PreparedInput)
        command_result = common.CommandResult(["runner"], 0, 0.1, False)
        with mock.patch("debug.common.sha256_file", return_value="a" * 64), \
                mock.patch("debug.production_runner.run_internal",
                        return_value=command_result) as runner:
            observed = debug._run_backend(
                "production-efi-ready", profile, None, ["internal"],
                Path("debug.log"), "quiet", {}, Path("esp"),
                Path("zero.efi"), Path("zero.sym"), typed,
            )
        self.assertIs(observed, command_result)
        self.assertIsNone(runner.call_args.kwargs["ovmf"])
        self.assertIs(runner.call_args.kwargs["prepared_firmware"], typed)

    def test_prepared_edge_uses_typed_record_and_verified_qemu_identity(self) -> None:
        profile_name = "qemu-integration-auto-prepare"
        profile = config.debug_profile(profile_name)
        plan = debug._resolve_auto_prepare_plan(profile_name, profile)
        assert plan is not None
        result = prepare_transaction._make_result(
            plan, "REUSED", {"kind": "CAS"}, False, "EXACT", (), Path("object"),
        )
        preparation_identity = "a" * 64
        qemu_identity = "b" * 64
        capture: dict[str, object] = {"runner_receipt": {
            "firmware_owner": "prepared-resource",
            "firmware_identity": result.resource_identity,
            "firmware_preparation_identity": preparation_identity,
            "qemu_argv_identity": qemu_identity,
        }}
        edge = debug._prepared_input_edge(
            profile_name, plan, result, preparation_identity, capture,
        )
        assert edge is not None
        self.assertEqual(edge["preparation_record_identity"], preparation_identity)
        self.assertEqual(edge["qemu_argv_identity"], qemu_identity)
        self.assertIsNone(debug._prepared_input_edge(
            profile_name, plan, result, "c" * 64, capture,
        ))

    def test_auto_prepare_reports_missing_effect_module_without_building(self) -> None:
        original_import = builtins.__import__

        def blocked_import(name, globals=None, locals=None, fromlist=(), level=0):
            if name == "prepare_transaction":
                raise ImportError("blocked prepare_transaction")
            return original_import(name, globals, locals, fromlist, level)

        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("builtins.__import__", side_effect=blocked_import), \
                    mock.patch("debug.common.make_result_dir", return_value=result_dir), \
                    mock.patch("debug.common.new_run_id", return_value="auto-import-failure"), \
                    mock.patch("debug.common.git_identity", return_value={}), \
                    mock.patch("debug.build.run") as run_build:
                status = debug.run(arguments(
                    profile="qemu-integration-auto-prepare", output="quiet",
                    build_policy="ensure",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["prepare_terminal"]["reason"], "REJECTED")
        self.assertIn("blocked prepare_transaction", manifest["prepare_error"])
        run_build.assert_not_called()


if __name__ == "__main__":
    unittest.main()
