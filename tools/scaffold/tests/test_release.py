from __future__ import annotations

import argparse
import builtins
import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import config
import release
import prepare_store


class ReleaseTests(unittest.TestCase):
    def test_fresh_firmware_closes_pair_when_source_close_fails(self) -> None:
        resource = mock.Mock()
        resource.open_object_locked.return_value = 41
        resource.lock.return_value = contextlib.nullcontext()
        firmware = mock.Mock()
        firmware.close.side_effect = RuntimeError("pair close failed")
        store = mock.Mock()
        store.reuse_resource.return_value = resource
        edge: dict[str, object] = {
            "resource_identity": "zero+resource:v1/file/v1?sha256=" + "a" * 64 + "&size=1",
            "resource_name": "ovmf", "consumer_key": "debug",
        }
        with mock.patch("prepare_store.PrepareStore", return_value=store), \
                mock.patch("prepared_input.prepare_file_v1", return_value=firmware), \
                mock.patch("release.os.close", side_effect=OSError("source close failed")):
            with self.assertRaisesRegex(OSError, "source close failed"):
                release._fresh_firmware(edge)
        firmware.close.assert_called_once_with()

    def test_fresh_firmware_closes_pair_when_shared_unlock_fails(self) -> None:
        @contextlib.contextmanager
        def failing_lock():
            yield
            raise prepare_store.PrepareUnlockError("unlock failed")

        resource = mock.Mock()
        resource.open_object_locked.return_value = 42
        resource.lock.return_value = failing_lock()
        firmware = mock.Mock()
        firmware.close.side_effect = RuntimeError("pair close failed")
        store = mock.Mock()
        store.reuse_resource.return_value = resource
        edge: dict[str, object] = {
            "resource_identity": "zero+resource:v1/file/v1?sha256=" + "b" * 64 + "&size=1",
            "resource_name": "ovmf", "consumer_key": "debug",
        }
        with mock.patch("prepare_store.PrepareStore", return_value=store), \
                mock.patch("prepared_input.prepare_file_v1", return_value=firmware), \
                mock.patch("release.os.close"):
            with self.assertRaisesRegex(prepare_store.PrepareUnlockError, "unlock failed"):
                release._fresh_firmware(edge)
        firmware.close.assert_called_once_with()

    def test_release_without_firmware_edges_does_not_import_store(self) -> None:
        original_import = builtins.__import__

        def blocked_import(name, globals=None, locals=None, fromlist=(), level=0):
            if name == "prepare_store":
                raise ImportError("blocked prepare_store")
            return original_import(name, globals, locals, fromlist, level)

        with mock.patch("builtins.__import__", side_effect=blocked_import):
            self.assertIsNone(release._preflight_firmware([]))

    def test_profile_records_invalid_legacy_gates_as_excluded(self) -> None:
        profile = config.release_profile("milestone")
        excluded = {item["id"] for item in profile["excluded"]}
        self.assertIn("efi-relocation-gcc-clang", excluded)

    def test_unknown_only_step_is_rejected(self) -> None:
        arguments = argparse.Namespace(profile="milestone", only=["missing"], output="quiet")
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(release.run(arguments), 1)
        self.assertIn("available steps:", output.getvalue())
        self.assertIn("repository", output.getvalue())

    def test_production_ready_only_expands_before_firmware_preflight(self) -> None:
        profile = config.release_profile("milestone")
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("release.config.release_profile", return_value=profile), \
                    mock.patch("release.config.profile_identity", return_value="profile"), \
                    mock.patch("release.common.make_result_dir", return_value=result_dir), \
                    mock.patch("release.common.new_run_id", return_value="only-expansion"), \
                    mock.patch(
                        "release._preflight_firmware",
                        side_effect=prepare_store.PrepareStoreUnavailable("stop after expansion"),
                    ), \
                    mock.patch("release.common.print_result_path"):
                status = release.run(argparse.Namespace(
                    profile="milestone", only=["production-ready-smoke"], output="quiet",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["requested_steps"], ["production-ready-smoke"])
        self.assertEqual(manifest["expanded_steps"], [
            "production-acceptance-artifacts", "production-ready-smoke",
        ])
        self.assertEqual(
            [edge["consumer_key"] for edge in manifest["firmware_edges"]],
            ["production-ready-smoke"],
        )

    def test_debug_step_uses_scaffold(self) -> None:
        argv = release._step_argv({"kind": "debug", "target_profile": "qemu-release-xapic"}, "quiet")
        self.assertEqual(argv[:3], ["./scaffold", "debug", "qemu-release-xapic"])

    def test_matrix_step_uses_matrix_transaction(self) -> None:
        argv = release._step_argv({
            "kind": "matrix", "target_profile": "topology",
            "filters": ["qemu_accel=tcg"],
        }, "quiet")
        self.assertEqual(argv, [
            "./scaffold", "debug-matrix", "topology", "--output", "quiet",
            "--filter", "qemu_accel=tcg",
        ])

    def test_release_uses_one_host_unittest_matrix(self) -> None:
        steps = config.release_profile("milestone")["steps"]
        unittest_steps = [step for step in steps if "host-unittest" in str(step["id"])]
        self.assertEqual(len(unittest_steps), 1)
        self.assertEqual(unittest_steps[0]["kind"], "matrix")
        self.assertEqual(unittest_steps[0]["target_profile"], "host-unittest")

    def test_production_artifact_step_uses_release_build(self) -> None:
        argv = release._step_argv({"kind": "production-artifacts", "target_profile": "production-generic"}, "quiet")
        self.assertEqual(
            argv,
            ["./scaffold", "build", "production-generic", "--mode", "release", "--output", "quiet"],
        )

    def test_production_smoke_binds_archived_efi_hash(self) -> None:
        artifact_set = {
            "build_profile": "production-generic-acceptance",
            "artifacts": [{"role": "efi", "path": "output/archive/zero.efi", "sha256": "abc"}],
        }
        argv = release._production_smoke_argv(
            "generic", artifact_set, "qemu-system-x86_64")
        self.assertEqual(argv[-1], "abc")
        self.assertEqual(argv[:3], ["internal", "production-efi-ready", "generic"])
        self.assertTrue(argv[3].endswith("output/archive/zero.efi"))
        self.assertNotIn("OVMF_CODE_4M.fd", argv)

    def test_production_smoke_rejects_wrong_artifact_profile(self) -> None:
        artifact_set = {
            "build_profile": "production-generic",
            "artifacts": [{"role": "efi", "path": "output/archive/zero.efi", "sha256": "abc"}],
        }
        with self.assertRaisesRegex(ValueError, "does not match"):
            release._production_smoke_argv(
                "device-acceptance", artifact_set, "qemu-system-x86_64")

    def test_production_artifact_firmware_observation_has_no_path_or_membership(self) -> None:
        inputs = release._production_execution_inputs()
        firmware = inputs["firmware"]
        self.assertEqual(
            firmware["input_owner"], "release-readonly-prepared-resource",
        )
        self.assertNotIn("path", firmware)
        self.assertNotIn("artifact", firmware)
        self.assertNotIn("provenance", firmware)

    def test_archived_artifact_set_rejects_noncanonical_member_path(self) -> None:
        output = release.common.REPO_ROOT / "output"
        output.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=output) as directory:
            archive = Path(directory)
            external = output / "mutable-zero.efi"
            external.write_bytes(b"efi")
            try:
                artifacts = []
                for role, filename, content in (
                        ("symbols", "libzero.so", b"symbols"),
                        ("efi", "zero.efi", b"efi"),
                        ("production-init", "production_init.bin", b"init")):
                    path = archive / filename
                    path.write_bytes(content)
                    identity = release.common.file_identity(path)
                    artifacts.append(dict(identity, role=role))
                artifacts[1] = dict(release.common.file_identity(external), role="efi")
                roles = {item["role"]: {
                    "filename": {"symbols": "libzero.so", "efi": "zero.efi",
                                 "production-init": "production_init.bin"}[item["role"]],
                    "bytes": item["bytes"], "sha256": item["sha256"],
                } for item in artifacts}
                projection = {
                    "schema": "scaffold.production-artifact-set.v1",
                    "build_identity": "build",
                    "build_profile": "production-generic",
                    "repository": {},
                    "roles": roles,
                    "execution_inputs": release._production_execution_inputs(),
                }
                identity = release.common.value_identity(projection)
                manifest = dict(projection, identity=identity, artifacts=artifacts)
                (archive / "production-artifact-set.json").write_text(
                    json.dumps(manifest), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "path is not canonical"):
                    release._load_production_artifact_set(archive, identity)

                canonical_efi = archive / "zero.efi"
                canonical_efi.unlink()
                canonical_efi.symlink_to(external)
                artifacts[1] = dict(release.common.file_identity(canonical_efi), role="efi")
                roles["efi"] = {
                    "filename": "zero.efi", "bytes": artifacts[1]["bytes"],
                    "sha256": artifacts[1]["sha256"],
                }
                projection["roles"] = roles
                identity = release.common.value_identity(projection)
                manifest = dict(projection, identity=identity, artifacts=artifacts)
                (archive / "production-artifact-set.json").write_text(
                    json.dumps(manifest), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "path is not canonical"):
                    release._load_production_artifact_set(archive, identity)

                alias = output / f"{archive.name}-alias"
                alias.symlink_to(archive, target_is_directory=True)
                try:
                    with self.assertRaisesRegex(ValueError, "archive path contains a symlink"):
                        release._load_production_artifact_set(alias, identity)
                finally:
                    alias.unlink()
            finally:
                external.unlink(missing_ok=True)

    def test_milestone_receipt_requires_shipping_and_completion_profiles(self) -> None:
        generic = {"build_profile": "production-generic", "identity": "generic"}
        device = {"build_profile": "production-device-acceptance", "identity": "device"}
        generic_acceptance = {
            "build_profile": "production-generic-acceptance", "identity": "generic-acceptance",
        }
        device_completion = {
            "build_profile": "production-device-acceptance-completion", "identity": "device-completion",
        }
        manifest = {
            "profile": "milestone",
            "run_id": "run",
            "repository": {"content_identity": "repo"},
            "repository_stable": True,
            "excluded": [],
            "steps": [
                {"production_artifact_set": generic},
                {"production_artifact_set": generic_acceptance},
                {"production_artifact_set": device},
                {"production_artifact_set": device_completion},
            ],
        }
        with tempfile.TemporaryDirectory() as directory:
            path = release._write_milestone_receipt(Path(directory), manifest)
            receipt = json.loads(path.read_text())
        self.assertEqual(receipt["production_artifact_set"]["identity"], "generic")
        self.assertEqual(receipt["production_device_artifact_set"]["identity"], "device")
        self.assertEqual(
            [item["identity"] for item in receipt["acceptance_artifact_sets"]],
            ["generic-acceptance", "device-completion"],
        )

    def test_debug_receipt_retains_uart_transport_evidence(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result = root / "result"
            result.mkdir()
            (root / "step.log").write_text("result: result\n", encoding="utf-8")
            (result / "manifest.json").write_text(json.dumps({
                "capture": {
                    "runner_receipt": {"inject": ["fatal-uart-busy"]},
                    "runner_terminal": {"qemu_status": "9"},
                    "serial": {"bytes": 318, "sha256": "abc"},
                    "active_manifest": {"sha256": "def"},
                    "active_payload": {"sha256": "ghi"},
                },
            }), encoding="utf-8")
            with mock.patch.object(release.common, "REPO_ROOT", root):
                receipt = release._debug_receipt(root / "step.log")
        self.assertEqual(receipt["runner_terminal"]["qemu_status"], "9")
        self.assertEqual(receipt["serial"]["sha256"], "abc")
        self.assertEqual(receipt["active_manifest"]["sha256"], "def")
        self.assertEqual(receipt["active_payload"]["sha256"], "ghi")

    def test_host_debug_step_is_not_treated_as_uart_receipt(self) -> None:
        self.assertFalse(release._is_uart_busy_debug_step({
            "kind": "debug", "target_profile": "host-registry-backend",
        }))

    def test_preflight_failure_publishes_closed_edges_without_starting_child(self) -> None:
        profile = {
            "require_clean": False,
            "excluded": [],
            "steps": [{
                "id": "active-release", "kind": "debug",
                "target_profile": "qemu-release-guest", "execution_inputs": {
                    "firmware": {
                        "input_owner": "release-readonly-prepared-resource",
                        "resource": "ovmf", "consumer_role": "qemu-pflash-code",
                    },
                },
                "timeout_seconds": 60,
            }],
            "qemu_path": "qemu-system-x86_64",
        }
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("release.config.release_profile", return_value=profile), \
                    mock.patch("release.common.make_result_dir", return_value=result_dir), \
                    mock.patch("release.common.new_run_id", return_value="release-test"), \
                    mock.patch("release._preflight_firmware",
                               side_effect=prepare_store.PrepareStoreUnavailable("missing lock")), \
                    mock.patch("release.common.print_result_path"), \
                    mock.patch("release.common.git_identity") as git_identity, \
                    mock.patch("release.common.run_command") as run_child, \
                    mock.patch("release.debug.run") as run_debug:
                status = release.run(argparse.Namespace(
                    profile="milestone", only=[], output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["firmware_edges"][0]["status"], "FAILED")
        self.assertEqual(
            manifest["firmware_edges"][0]["failure_reason"],
            "LOCK_UNAVAILABLE",
        )
        identity = manifest.pop("identity")
        self.assertEqual(identity, release.common.value_identity(manifest))
        git_identity.assert_not_called()
        run_child.assert_not_called()
        run_debug.assert_not_called()

    def test_missing_effect_module_fails_required_firmware_preflight(self) -> None:
        profile = {
            "require_clean": False,
            "excluded": [],
            "steps": [{
                "id": "active-release", "kind": "debug",
                "target_profile": "qemu-release-guest", "execution_inputs": {
                    "firmware": {
                        "input_owner": "release-readonly-prepared-resource",
                        "resource": "ovmf", "consumer_role": "qemu-pflash-code",
                    },
                },
                "timeout_seconds": 60,
            }],
            "qemu_path": "qemu-system-x86_64",
        }
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("release.config.release_profile", return_value=profile), \
                    mock.patch("release.common.make_result_dir", return_value=result_dir), \
                    mock.patch("release.common.new_run_id", return_value="release-import-failure"), \
                    mock.patch("release._preflight_firmware",
                               side_effect=ImportError("blocked prepare_store")), \
                    mock.patch("release.common.print_result_path"), \
                    mock.patch("release.common.run_command") as run_child:
                status = release.run(argparse.Namespace(
                    profile="milestone", only=[], output="quiet"))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertIn("blocked prepare_store", manifest["preflight_error"])
        self.assertEqual(manifest["firmware_edges"][0]["failure_reason"], "PREFLIGHT_UNAVAILABLE")
        run_child.assert_not_called()

    def test_interrupted_started_matrix_instance_marks_edge_failed(self) -> None:
        step = {
            "id": "topology", "kind": "matrix", "target_profile": "topology",
            "filters": [], "timeout_seconds": 60,
            "execution_inputs": {
                "firmware": {
                    "input_owner": "release-readonly-prepared-resource",
                    "resource": "ovmf", "consumer_role": "qemu-pflash-code",
                },
            },
        }
        profile = {
            "require_clean": False, "excluded": [], "steps": [step],
            "qemu_path": "qemu-system-x86_64",
        }
        matrix_profile = {
            "profile": "qemu-topology", "parameters": {}, "exclude": [],
        }
        key = release.matrix.consumer_key("topology", 1, {})

        def interrupt(arguments: argparse.Namespace, **_kwargs: object) -> int:
            arguments.instance_results = [{
                "consumer_key": key, "status": "FAIL", "error": "INTERRUPTED",
            }]
            raise KeyboardInterrupt

        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("release.config.release_profile", return_value=profile), \
                    mock.patch("release.config.matrix_profile", return_value=matrix_profile), \
                    mock.patch("release.matrix._instances", return_value=[{}]), \
                    mock.patch("release.common.make_result_dir", return_value=result_dir), \
                    mock.patch("release.common.new_run_id", return_value="matrix-interrupt"), \
                    mock.patch("release._preflight_firmware"), \
                    mock.patch("release.common.git_identity", return_value={"content_identity": "x"}), \
                    mock.patch("release.matrix.run", side_effect=interrupt), \
                    mock.patch("release.common.print_result_path"):
                status = release.run(argparse.Namespace(
                    profile="milestone", only=[], output="quiet",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 130)
        self.assertEqual(manifest["firmware_edges"][0]["status"], "FAILED")
        self.assertEqual(
            manifest["firmware_edges"][0]["failure_reason"], "HANDOFF_ERROR",
        )

    def test_matrix_close_failure_closes_only_started_consumer_edge(self) -> None:
        step = {
            "id": "topology", "kind": "matrix", "target_profile": "topology",
            "filters": [], "timeout_seconds": 60,
            "execution_inputs": {
                "firmware": {
                    "input_owner": "release-readonly-prepared-resource",
                    "resource": "ovmf", "consumer_role": "qemu-pflash-code",
                },
            },
        }
        profile = {
            "require_clean": False, "excluded": [], "steps": [step],
            "qemu_path": "qemu-system-x86_64",
        }
        instances = [{"qemu_smp": 1}, {"qemu_smp": 2}]
        started_key = release.matrix.consumer_key("topology", 1, instances[0])

        def close_failure(arguments: argparse.Namespace, **_kwargs: object) -> int:
            arguments.instance_results = [{
                "consumer_key": started_key,
                "status": "FAIL",
                "error": "HANDOFF_ERROR",
                "firmware_evidence": {
                    "preparation_record_identity": "a" * 64,
                    "qemu_argv_identity": "b" * 64,
                },
            }]
            return 1

        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("release.config.release_profile", return_value=profile), \
                    mock.patch("release.config.matrix_profile", return_value={
                        "profile": "qemu-topology", "parameters": {}, "exclude": [],
                    }), \
                    mock.patch("release.matrix._instances", return_value=instances), \
                    mock.patch("release.common.make_result_dir", return_value=result_dir), \
                    mock.patch("release.common.new_run_id", return_value="matrix-close-failure"), \
                    mock.patch("release._preflight_firmware"), \
                    mock.patch("release.common.git_identity", return_value={"content_identity": "x"}), \
                    mock.patch("release.matrix.run", side_effect=close_failure), \
                    mock.patch("release.common.print_result_path"):
                status = release.run(argparse.Namespace(
                    profile="milestone", only=[], output="quiet",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        self.assertEqual(status, 1)
        self.assertEqual(manifest["firmware_edges"][0]["status"], "FAILED")
        self.assertEqual(
            manifest["firmware_edges"][0]["failure_reason"], "HANDOFF_ERROR",
        )
        self.assertEqual(manifest["firmware_edges"][1]["status"], "NOT_REACHED")
        self.assertEqual(
            manifest["firmware_edges"][1]["failure_reason"], "STEP_NOT_REACHED",
        )

    def test_production_backend_zero_and_close_failure_preserve_receipt(self) -> None:
        smoke = {
            "id": "production-smoke", "kind": "production-smoke",
            "target_profile": "generic", "timeout_seconds": 60,
            "execution_inputs": {"firmware": {"resource": "ovmf"}},
        }
        profile = {
            "require_clean": False, "excluded": [], "qemu_path": "qemu-system-x86_64",
            "steps": [{
                "id": "artifacts", "kind": "production-artifacts",
                "target_profile": "production-generic-acceptance", "timeout_seconds": 60,
            }, smoke],
        }
        artifact_set = {
            "identity": "artifact-set", "build_identity": "build",
            "build_profile": "production-generic-acceptance",
            "artifacts": [
                {"role": "efi", "path": "output/zero.efi", "sha256": "c" * 64},
                {"role": "symbols", "path": "output/libzero.so", "sha256": "d" * 64},
            ],
        }
        firmware = mock.Mock(record_identity="e" * 64)
        firmware.close.side_effect = RuntimeError("firmware close failed")
        receipt = {
            "receipt": {
                "firmware_preparation_identity": "e" * 64,
                "qemu_argv_identity": "f" * 64,
            },
            "terminal": {"qemu_status": "0"},
        }

        def run_backend(**kwargs: object) -> release.common.CommandResult:
            environment = kwargs["environment"]
            assert isinstance(environment, dict)
            receipt_dir = Path(str(environment["ZERO_QEMU_RECEIPT_DIR"]))
            receipt_dir.mkdir(parents=True, exist_ok=True)
            (receipt_dir / "receipt-complete").touch()
            return release.common.CommandResult([], 0, 0.1, False)

        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("release.config.release_profile", return_value=profile), \
                    mock.patch("release.config.profile_identity", return_value="profile"), \
                    mock.patch("release.common.make_result_dir", return_value=result_dir), \
                    mock.patch("release.common.new_run_id", return_value="production-cleanup"), \
                    mock.patch("release._preflight_firmware"), \
                    mock.patch("release.common.git_identity", return_value={"content_identity": "x"}), \
                    mock.patch("release._production_artifact_set", return_value=(
                        release.common.CommandResult([], 0, 0.1, False), artifact_set,
                    )), mock.patch("release._fresh_firmware", return_value=firmware), \
                    mock.patch("release.production_runner.run_internal", side_effect=run_backend), \
                    mock.patch("release._validate_production_receipt", return_value=receipt), \
                    mock.patch("release.common.print_result_path"):
                status = release.run(argparse.Namespace(
                    profile="milestone", only=[], output="quiet",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        step = manifest["steps"][1]
        self.assertEqual(status, 1)
        self.assertEqual(step["exit_code"], 0)
        self.assertEqual(step["runner_receipt"], receipt)
        self.assertEqual(step["cleanup_error"]["message"], "firmware close failed")
        self.assertEqual(manifest["firmware_edges"][0]["failure_reason"], "HANDOFF_ERROR")

    def test_debug_backend_nonzero_and_close_failure_preserve_receipt(self) -> None:
        step = {
            "id": "debug", "kind": "debug", "target_profile": "qemu-release-guest",
            "timeout_seconds": 60,
            "execution_inputs": {"firmware": {"resource": "ovmf"}},
        }
        profile = {
            "require_clean": False, "excluded": [], "steps": [step],
            "qemu_path": "qemu-system-x86_64",
        }
        firmware = mock.Mock()
        firmware.close.side_effect = RuntimeError("firmware close failed")

        def run_debug(namespace: argparse.Namespace, **_kwargs: object) -> int:
            namespace.firmware_evidence = {
                "preparation_record_identity": "a" * 64,
                "qemu_argv_identity": "b" * 64,
            }
            namespace.result_path = Path("result/debug")
            return 7

        debug_receipt = {"result": "result/debug", "runner_receipt": {}}
        with tempfile.TemporaryDirectory() as directory:
            result_dir = Path(directory) / "result"
            result_dir.mkdir()
            with mock.patch("release.config.release_profile", return_value=profile), \
                    mock.patch("release.config.profile_identity", return_value="profile"), \
                    mock.patch("release.common.make_result_dir", return_value=result_dir), \
                    mock.patch("release.common.new_run_id", return_value="debug-cleanup"), \
                    mock.patch("release._preflight_firmware"), \
                    mock.patch("release.common.git_identity", return_value={"content_identity": "x"}), \
                    mock.patch("release._fresh_firmware", return_value=firmware), \
                    mock.patch("release.debug.run", side_effect=run_debug), \
                    mock.patch("release._is_uart_busy_debug_step", return_value=True), \
                    mock.patch("release._debug_receipt_path", return_value=debug_receipt), \
                    mock.patch("release.common.print_result_path"):
                status = release.run(argparse.Namespace(
                    profile="milestone", only=[], output="quiet",
                ))
            manifest = json.loads((result_dir / "manifest.json").read_text())
        result = manifest["steps"][0]
        self.assertEqual(status, 1)
        self.assertEqual(result["exit_code"], 7)
        self.assertEqual(result["debug_receipt"], debug_receipt)
        self.assertEqual(result["cleanup_error"]["message"], "firmware close failed")
        self.assertEqual(manifest["firmware_edges"][0]["failure_reason"], "HANDOFF_ERROR")


if __name__ == "__main__":
    unittest.main()
