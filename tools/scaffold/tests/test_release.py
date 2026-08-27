from __future__ import annotations

import argparse
import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import config
import release


class ReleaseTests(unittest.TestCase):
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
            "execution_inputs": {"ovmf": {
                "path": "OVMF_CODE_4M.fd", "bytes": 1, "sha256": "firmware"}},
            "artifacts": [{"role": "efi", "path": "output/archive/zero.efi", "sha256": "abc"}],
        }
        with mock.patch.object(Path, "is_file", return_value=True), \
                mock.patch.object(release.common, "file_identity",
                                  return_value=artifact_set["execution_inputs"]["ovmf"]):
            argv = release._production_smoke_argv(
                "generic", artifact_set, "qemu-system-x86_64")
        self.assertEqual(argv[-2:], ["abc", "generic"])
        self.assertEqual(argv[2:4], ["--qemu-path", "qemu-system-x86_64"])
        self.assertTrue(argv[5].endswith("output/archive/zero.efi"))
        self.assertEqual(argv[:2], ["python3", "tools/scaffold/production_runner.py"])

    def test_production_smoke_rejects_wrong_artifact_profile(self) -> None:
        artifact_set = {
            "build_profile": "production-generic",
            "execution_inputs": {"ovmf": {
                "path": "OVMF_CODE_4M.fd", "bytes": 1, "sha256": "firmware"}},
            "artifacts": [{"role": "efi", "path": "output/archive/zero.efi", "sha256": "abc"}],
        }
        with self.assertRaisesRegex(ValueError, "does not match"):
            release._production_smoke_argv(
                "device-acceptance", artifact_set, "qemu-system-x86_64")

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
                execution_inputs = {"ovmf": {
                    "path": str(external.relative_to(release.common.REPO_ROOT)),
                    "bytes": 3,
                    "sha256": release.common.sha256_file(external),
                }}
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
                    "execution_inputs": execution_inputs,
                    "roles": roles,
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


if __name__ == "__main__":
    unittest.main()
