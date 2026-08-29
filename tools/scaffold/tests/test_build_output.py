from __future__ import annotations

import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import build_output
import common


def make_variables(**overrides: str) -> dict[str, str]:
    values = {
        "ARCH": "x86_64",
        "BUILD_MODE": "debug",
        "PRODUCTION_INIT_PROFILE": "generic",
        "PRODUCTION_ACCEPTANCE_COMPLETION": "0",
        "PRODUCTION_SMOKE_INJECT_MASK": "0",
        "PRODUCTION_ADAPTER_INJECT_MASK": "0",
        "QEMU_INTEGRATION_TEST": "0",
        "VTD_DENY_ALL_ACTIVATION": "0",
    }
    values.update(overrides)
    return values


class BuildOutputTests(unittest.TestCase):
    def test_namespace_tracks_physical_object_directory(self) -> None:
        production = build_output.resolve_namespace(make_variables(), "gcc")
        integration = build_output.resolve_namespace(
            make_variables(QEMU_INTEGRATION_TEST="1"), "gcc",
        )
        clang = build_output.resolve_namespace(make_variables(), "clang")
        self.assertEqual(
            production.relative_object_dir,
            "output/obj/debug/x86_64-gcc-production-generic",
        )
        self.assertEqual(
            integration.relative_object_dir,
            "output/obj/debug/x86_64-gcc-qemu-integration",
        )
        self.assertNotEqual(production.identity, integration.identity)
        self.assertNotEqual(production.identity, clang.identity)

    def test_writer_excludes_consumer(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with mock.patch.object(common, "REPO_ROOT", root):
                namespace = build_output.resolve_namespace(make_variables(), "gcc")
                with build_output.namespace_lock(namespace, exclusive=True):
                    with self.assertRaisesRegex(
                        build_output.BuildOutputError, "timed out",
                    ):
                        with build_output.namespace_lock(
                            namespace, exclusive=False, timeout_seconds=0.01,
                        ):
                            self.fail("consumer acquired writer-held namespace")

    def test_consumer_does_not_bootstrap_missing_lock(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with mock.patch.object(common, "REPO_ROOT", root):
                namespace = build_output.resolve_namespace(make_variables(), "gcc")
                with self.assertRaisesRegex(
                    build_output.BuildOutputError, "lock is unavailable",
                ):
                    with build_output.namespace_lock(namespace, exclusive=False):
                        self.fail("consumer created a missing lock")
                self.assertFalse(namespace.lock_path.exists())

    def test_consumer_rejects_unsafe_lock_without_repair(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with mock.patch.object(common, "REPO_ROOT", root):
                namespace = build_output.resolve_namespace(make_variables(), "gcc")
                with build_output.namespace_lock(namespace, exclusive=True):
                    pass
                os.chmod(namespace.lock_path, 0o640)
                with self.assertRaisesRegex(
                    build_output.BuildOutputError, "exact 0600",
                ):
                    with build_output.namespace_lock(namespace, exclusive=False):
                        self.fail("consumer accepted an unsafe lock")
                self.assertEqual(namespace.lock_path.stat().st_mode & 0o777, 0o640)

    def test_consumer_rejects_multiply_linked_lock(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with mock.patch.object(common, "REPO_ROOT", root):
                namespace = build_output.resolve_namespace(make_variables(), "gcc")
                with build_output.namespace_lock(namespace, exclusive=True):
                    pass
                alias = namespace.lock_path.with_suffix(".alias")
                os.link(namespace.lock_path, alias)
                with self.assertRaisesRegex(
                    build_output.BuildOutputError, "invalid type or owner",
                ):
                    with build_output.namespace_lock(namespace, exclusive=False):
                        self.fail("consumer accepted a multiply linked lock")

    def test_snapshot_revalidates_and_makes_read_only_copy(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repository = {
                "commit": "a" * 40,
                "content_identity": "b" * 64,
            }
            with mock.patch.object(common, "REPO_ROOT", root), \
                    mock.patch.object(common, "git_identity", return_value=repository):
                namespace = build_output.resolve_namespace(make_variables(), "gcc")
                artifact = namespace.object_dir / "zero.efi"
                artifact.parent.mkdir(parents=True)
                artifact.write_bytes(b"efi")
                with build_output.namespace_lock(namespace, exclusive=True):
                    pass
                identity = common.file_identity(artifact)
                result = {
                    "schema": "scaffold.build-result.v1",
                    "status": "PASS",
                    "profile": "production-generic",
                    "build_identity": "build",
                    "repository": repository,
                    "build_output_namespace": {
                        "identity": namespace.identity,
                        "record": namespace.record,
                    },
                    "artifacts": [dict(identity, role="efi")],
                }
                result_path = root / "output/results/build.json"
                result_path.parent.mkdir(parents=True)
                result_path.write_text(json.dumps(result), encoding="utf-8")
                snapshot_root = root / "output/snapshot"
                snapshotted = build_output.snapshot_build_result(
                    namespace,
                    result_path,
                    profile="production-generic",
                    build_identity="build",
                    required_roles=("efi",),
                    snapshot_root=snapshot_root,
                )
                copied = snapshot_root / "efi"
                self.assertEqual(copied.read_bytes(), b"efi")
                self.assertEqual(copied.stat().st_mode & 0o222, 0)
                self.assertEqual(snapshotted["artifacts"][0]["sha256"], identity["sha256"])
                self.assertTrue((snapshot_root / "manifest.json").is_file())

    def test_snapshot_rejects_changed_artifact(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repository = {
                "commit": "a" * 40,
                "content_identity": "b" * 64,
            }
            with mock.patch.object(common, "REPO_ROOT", root), \
                    mock.patch.object(common, "git_identity", return_value=repository):
                namespace = build_output.resolve_namespace(make_variables(), "gcc")
                artifact = namespace.object_dir / "zero.efi"
                artifact.parent.mkdir(parents=True)
                artifact.write_bytes(b"changed")
                with build_output.namespace_lock(namespace, exclusive=True):
                    pass
                result = {
                    "schema": "scaffold.build-result.v1",
                    "status": "PASS",
                    "profile": "production-generic",
                    "build_identity": "build",
                    "repository": repository,
                    "build_output_namespace": {
                        "identity": namespace.identity,
                        "record": namespace.record,
                    },
                    "artifacts": [{
                        "role": "efi",
                        "path": str(artifact.relative_to(root)),
                        "bytes": 3,
                        "sha256": "0" * 64,
                    }],
                }
                result_path = root / "output/results/build.json"
                result_path.parent.mkdir(parents=True)
                result_path.write_text(json.dumps(result), encoding="utf-8")
                with self.assertRaisesRegex(
                    build_output.BuildOutputError, "identity mismatch",
                ):
                    build_output.snapshot_build_result(
                        namespace,
                        result_path,
                        profile="production-generic",
                        build_identity="build",
                        required_roles=("efi",),
                        snapshot_root=root / "output/snapshot",
                    )

    def test_snapshot_rejects_artifact_from_other_namespace(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repository = {
                "commit": "a" * 40,
                "content_identity": "b" * 64,
            }
            with mock.patch.object(common, "REPO_ROOT", root), \
                    mock.patch.object(common, "git_identity", return_value=repository):
                namespace = build_output.resolve_namespace(make_variables(), "gcc")
                other_namespace = build_output.resolve_namespace(make_variables(), "clang")
                artifact = other_namespace.object_dir / "zero.efi"
                artifact.parent.mkdir(parents=True)
                artifact.write_bytes(b"efi")
                with build_output.namespace_lock(namespace, exclusive=True):
                    pass
                result = {
                    "schema": "scaffold.build-result.v1",
                    "status": "PASS",
                    "profile": "production-generic",
                    "build_identity": "build",
                    "repository": repository,
                    "build_output_namespace": {
                        "identity": namespace.identity,
                        "record": namespace.record,
                    },
                    "artifacts": [dict(common.file_identity(artifact), role="efi")],
                }
                result_path = root / "output/results/build.json"
                result_path.parent.mkdir(parents=True)
                result_path.write_text(json.dumps(result), encoding="utf-8")
                with self.assertRaisesRegex(
                    build_output.BuildOutputError,
                    "outside locked build output namespace",
                ):
                    build_output.snapshot_build_result(
                        namespace,
                        result_path,
                        profile="production-generic",
                        build_identity="build",
                        required_roles=("efi",),
                        snapshot_root=root / "output/snapshot",
                    )


if __name__ == "__main__":
    unittest.main()
