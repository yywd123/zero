from __future__ import annotations

import sys
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from checkers import (
    CheckContext,
    CONFIRMED_THIRD_PARTY_EVIDENCE,
    CONFIRMED_THIRD_PARTY_RULES,
    MIT_PUBLIC_HEADER_PATHS,
    _confirmed_third_party_rule_violations,
    _inventory_identity_digest,
    _path_set_digest,
    _post_cutover_history_violations,
    _spdx_annotation_violations,
    _index_supporting_path_digest,
    _supporting_path_digest,
    run,
)


class CheckerHelperTests(unittest.TestCase):
    def test_path_set_digest_is_order_independent_and_path_delimited(self) -> None:
        self.assertEqual(_path_set_digest(["b", "a"]), _path_set_digest(["a", "b"]))
        self.assertNotEqual(_path_set_digest(["ab", "c"]), _path_set_digest(["a", "bc"]))

    def test_confirmed_third_party_rules_cannot_be_relabelled(self) -> None:
        rules = [
            {
                "id": rule_id,
                "class": expected["class"],
                "evidence": expected["evidence"],
                "paths": list(expected["paths"]),
            }
            for rule_id, expected in CONFIRMED_THIRD_PARTY_RULES.items()
        ]
        paths = [path for expected in CONFIRMED_THIRD_PARTY_RULES.values()
                 for path in expected["paths"]]
        paths.append("src/third-party/nanoprintf-impl.c")
        self.assertEqual(_confirmed_third_party_rule_violations(rules, paths), [])

        rules[0]["class"] = "ZERO_GPL_OWNED"
        violations = _confirmed_third_party_rule_violations(rules, paths)
        self.assertIn("confirmed third-party rule changed: musl-upstream", violations)

    def test_new_third_party_path_requires_an_explicit_owner(self) -> None:
        rules = [
            {
                "id": rule_id,
                "class": expected["class"],
                "evidence": expected["evidence"],
                "paths": list(expected["paths"]),
            }
            for rule_id, expected in CONFIRMED_THIRD_PARTY_RULES.items()
        ]
        violations = _confirmed_third_party_rule_violations(
            rules, ["include/third-party/new-vendor.h"])
        self.assertEqual(violations, [
            "third-party path lacks a confirmed explicit owner: "
            "include/third-party/new-vendor.h",
        ])

    def test_confirmed_third_party_evidence_cannot_be_relabelled(self) -> None:
        rules = [
            {
                "id": rule_id, "class": expected["class"],
                "evidence": expected["evidence"], "paths": list(expected["paths"]),
            }
            for rule_id, expected in CONFIRMED_THIRD_PARTY_RULES.items()
        ]
        evidence = {key: dict(value) for key, value in CONFIRMED_THIRD_PARTY_EVIDENCE.items()}
        paths = [path for expected in CONFIRMED_THIRD_PARTY_RULES.values()
                 for path in expected["paths"]]
        self.assertEqual(
            _confirmed_third_party_rule_violations(rules, paths, evidence), [])
        evidence["nanoprintf"]["current_license_expression"] = "GPL-3.0-only"
        self.assertIn(
            "confirmed third-party evidence changed: nanoprintf",
            _confirmed_third_party_rule_violations(rules, paths, evidence),
        )

    def test_spdx_annotations_must_match_inventory_projection(self) -> None:
        expected = {"owned.c": "GPL-3.0-only", "public.h": "MIT"}
        self.assertEqual(_spdx_annotation_violations([
            ("owned.c", 1, "// SPDX-License-Identifier: GPL-3.0-only"),
            ("public.h", 1, "/* SPDX-License-Identifier: MIT */"),
        ], expected), [])

        violations = _spdx_annotation_violations([
            ("owned.c", 1, "// SPDX-License-Identifier: MIT"),
            ("owned.c", 2, "// SPDX-License-Identifier GPL-3.0-only"),
            ("missing.c", 1, "// SPDX-License-Identifier: MIT"),
        ], expected)
        self.assertIn(
            "SPDX annotation disagrees with license inventory: owned.c: "
            "expected GPL-3.0-only, observed MIT", violations)
        self.assertIn("malformed SPDX annotation: owned.c:2", violations)
        self.assertIn("SPDX annotation has no license inventory owner: missing.c", violations)

    def test_post_cutover_history_binds_exact_parent_and_current_ancestry(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            subprocess.run(["git", "init", "-q"], cwd=root, check=True)

            def commit(message: str) -> str:
                (root / "state.txt").write_text(message + "\n", encoding="utf-8")
                subprocess.run(["git", "add", "state.txt"], cwd=root, check=True)
                subprocess.run([
                    "git", "-c", "user.name=Zero Test", "-c",
                    "user.email=zero@example.invalid", "commit", "-q", "-m", message,
                ], cwd=root, check=True)
                return subprocess.run(
                    ["git", "rev-parse", "HEAD"], cwd=root, check=True,
                    text=True, stdout=subprocess.PIPE).stdout.strip()

            historical = commit("historical MIT boundary")
            cutover = commit("license cutover")
            head = commit("post-cutover work")
            self.assertEqual(_post_cutover_history_violations(
                root, historical, cutover, head, 10), [])

            noncanonical = _post_cutover_history_violations(
                root, historical[:12], cutover, head, 10)
            self.assertIn(
                "post-cutover index historical MIT commit is not canonical", noncanonical)
            noncanonical_cutover = _post_cutover_history_violations(
                root, historical, cutover[:12], head, 10)
            self.assertIn(
                "post-cutover index license cutover commit is not canonical",
                noncanonical_cutover)
            wrong_parent = _post_cutover_history_violations(
                root, historical, head, head, 10)
            self.assertIn(
                "post-cutover index license cutover parent is not the historical MIT commit",
                wrong_parent)

            subprocess.run(["git", "checkout", "-q", "--orphan", "unrelated"],
                           cwd=root, check=True)
            unrelated = commit("unrelated root")
            unrelated_history = _post_cutover_history_violations(
                root, historical, unrelated, head, 10)
            self.assertIn(
                "post-cutover index license cutover commit is not an ancestor of HEAD",
                unrelated_history)

    def test_license_inventory_rejects_a_new_fallback_path(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "compliance").mkdir()
            (root / "owned.txt").write_text("owned\n", encoding="utf-8")
            (root / "evidence.txt").write_text("evidence\n", encoding="utf-8")
            subprocess.run(["git", "init", "-q"], cwd=root, check=True)
            policy_path = "compliance/license-inventory.toml"
            paths = [policy_path, "evidence.txt", "owned.txt"]
            evidence = "\n".join(
                f'{field} = "known"' for field in (
                    "git_origin", "copyright_holder", "current_license_expression",
                    "target_license_expression", "source_identity", "local_modification",
                    "build_distribution_role", "relicense_authority", "evidence"))
            candidate_supporting_digest = _supporting_path_digest(root, ["evidence.txt"])
            evidence += (f'\nsupporting_paths = ["evidence.txt"]\n'
                         f'supporting_digest = "{candidate_supporting_digest}"')
            policy = (
                'schema = "zero.license-inventory-policy.v1"\n'
                'snapshot_semantics = "working-tree-candidate"\n'
                f'expected_path_count = 3\nexpected_path_digest = "{_path_set_digest(paths)}"\n\n'
                f'[evidence.known]\n{evidence}\n\n'
                '[[rules]]\nid = "metadata"\nclass = "COMPLIANCE_METADATA"\n'
                'evidence = "known"\npaths = ["compliance/license-inventory.toml"]\n'
                f'expected_path_count = 1\nexpected_path_digest = "{_path_set_digest([policy_path])}"\n\n'
                '[[rules]]\nid = "project"\nclass = "ZERO_GPL_OWNED"\n'
                'evidence = "known"\nfallback = true\nexpected_path_count = 2\n'
                f'expected_path_digest = "{_path_set_digest(["evidence.txt", "owned.txt"])}"\n')
            (root / policy_path).write_text(policy, encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=root, check=True)
            subprocess.run([
                "git", "-c", "user.name=Zero Test", "-c", "user.email=zero@example.invalid",
                "commit", "-q", "-m", "inventory fixture"], cwd=root, check=True)
            deletion_base_commit = subprocess.run(
                ["git", "rev-parse", "HEAD"], cwd=root, check=True,
                text=True, stdout=subprocess.PIPE).stdout.strip()
            self.assertEqual(run("check-license-inventory", CheckContext(root, 10)).status, "PASS")

            (root / "owned.txt").unlink()
            deleted = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(deleted.status, "PASS")
            self.assertEqual(deleted.observed.get("path_count"), 3)

            (root / "unexpected.txt").write_text("new\n", encoding="utf-8")
            result = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("rule project path count changed: 3", result.failure_reason or "")

            (root / "unexpected.txt").unlink()
            anchor_policy = policy.replace(
                'snapshot_semantics = "working-tree-candidate"',
                'snapshot_semantics = "index-anchor"\n'
                f'deletion_base_commit = "{deletion_base_commit}"')
            evidence_oid = subprocess.run(
                ["git", "rev-parse", ":evidence.txt"], cwd=root, check=True,
                text=True, stdout=subprocess.PIPE).stdout.strip()
            anchor_supporting_digest = _index_supporting_path_digest(
                root, ["evidence.txt"], {"evidence.txt": ("100644", evidence_oid)})
            anchor_policy = anchor_policy.replace(
                f'supporting_digest = "{candidate_supporting_digest}"',
                f'supporting_digest = "{anchor_supporting_digest}"')
            (root / policy_path).write_text(anchor_policy, encoding="utf-8")
            subprocess.run(["git", "add", policy_path], cwd=root, check=True)
            subprocess.run(["git", "add", "-u", "owned.txt"], cwd=root, check=True)
            anchor = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(anchor.status, "PASS", anchor.failure_reason)
            self.assertEqual(anchor.observed.get("path_count"), 3)
            subprocess.run([
                "git", "-c", "user.name=Zero Test", "-c", "user.email=zero@example.invalid",
                "commit", "-q", "-m", "persist inventory anchor"], cwd=root, check=True)
            persisted = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(persisted.status, "PASS", persisted.failure_reason)
            self.assertEqual(persisted.observed.get("path_count"), 3)
            project_rule = next(rule for rule in persisted.observed["rules"]
                                if rule["id"] == "project")
            policy_oid = subprocess.run(
                ["git", "rev-parse", ":compliance/license-inventory.toml"], cwd=root,
                check=True, text=True, stdout=subprocess.PIPE).stdout.strip()
            evidence_oid = subprocess.run(
                ["git", "rev-parse", ":evidence.txt"], cwd=root,
                check=True, text=True, stdout=subprocess.PIPE).stdout.strip()
            owned_oid = subprocess.run(
                ["git", "rev-parse", f"{deletion_base_commit}:owned.txt"], cwd=root,
                check=True, text=True, stdout=subprocess.PIPE).stdout.strip()
            self.assertEqual(project_rule["identity_digest"], _inventory_identity_digest(
                ["evidence.txt", "owned.txt"], {
                    policy_path: f"index:100644:{policy_oid}",
                    "evidence.txt": f"index:100644:{evidence_oid}",
                    "owned.txt": f"deleted:100644:{owned_oid}",
                }))

            abbreviated = anchor_policy.replace(deletion_base_commit,
                                                deletion_base_commit[:12])
            (root / policy_path).write_text(abbreviated, encoding="utf-8")
            subprocess.run(["git", "add", policy_path], cwd=root, check=True)
            noncanonical = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(noncanonical.status, "FAIL")
            self.assertIn("deletion base commit is not canonical",
                          noncanonical.failure_reason or "")

            missing = anchor_policy.replace(deletion_base_commit, "f" * 40)
            (root / policy_path).write_text(missing, encoding="utf-8")
            subprocess.run(["git", "add", policy_path], cwd=root, check=True)
            invalid = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(invalid.status, "FAIL")
            self.assertIn("deletion base commit is invalid", invalid.failure_reason or "")

            descendant = subprocess.run([
                "git", "-c", "user.name=Zero Test", "-c", "user.email=zero@example.invalid",
                "commit-tree", "HEAD^{tree}", "-p", "HEAD", "-m", "descendant base"],
                cwd=root, check=True, text=True, stdout=subprocess.PIPE).stdout.strip()
            unrelated = anchor_policy.replace(deletion_base_commit, descendant)
            (root / policy_path).write_text(unrelated, encoding="utf-8")
            subprocess.run(["git", "add", policy_path], cwd=root, check=True)
            not_ancestor = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(not_ancestor.status, "FAIL")
            self.assertIn("deletion base commit is not an ancestor of HEAD",
                          not_ancestor.failure_reason or "")

            (root / policy_path).write_text(anchor_policy, encoding="utf-8")
            subprocess.run(["git", "add", policy_path], cwd=root, check=True)
            subprocess.run(["git", "replace", "HEAD", deletion_base_commit], cwd=root, check=True)
            replaced = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(replaced.status, "FAIL")
            self.assertIn("index anchor has active replace refs", replaced.failure_reason or "")
            subprocess.run(["git", "replace", "-d", "HEAD"], cwd=root, check=True)

            (root / "evidence.txt").write_text("worktree divergence\n", encoding="utf-8")
            divergent = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(divergent.status, "FAIL")
            self.assertIn("index anchor has unstaged changes", divergent.failure_reason or "")

            (root / "evidence.txt").write_text("evidence\n", encoding="utf-8")
            subprocess.run(
                ["git", "update-index", "--assume-unchanged", "evidence.txt"],
                cwd=root, check=True)
            (root / "evidence.txt").write_text("hidden divergence\n", encoding="utf-8")
            hidden_evidence = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(hidden_evidence.status, "FAIL")
            self.assertIn("index anchor has hidden index flags",
                          hidden_evidence.failure_reason or "")
            subprocess.run(
                ["git", "update-index", "--no-assume-unchanged", "evidence.txt"],
                cwd=root, check=True)
            (root / "evidence.txt").write_text("evidence\n", encoding="utf-8")

            (root / policy_path).write_text(anchor_policy + "\n# worktree-only\n", encoding="utf-8")
            subprocess.run(
                ["git", "update-index", "--assume-unchanged", policy_path],
                cwd=root, check=True)
            hidden_policy = run("check-license-inventory", CheckContext(root, 10))
            self.assertEqual(hidden_policy.status, "FAIL")
            self.assertIn("index anchor policy differs from worktree",
                          hidden_policy.failure_reason or "")

    def test_index_supporting_evidence_cannot_escape_snapshot(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "ignored.bin").write_bytes(b"ignored")
            with self.assertRaisesRegex(ValueError, "outside index snapshot"):
                _index_supporting_path_digest(root, ["ignored.bin"], {})

@unittest.skip("retired with the tracked OVMF closure")
class ThirdPartyReceiptTests(unittest.TestCase):
    def _package(self, root: Path, *, digest: str) -> None:
        package = root / "third-party/component/version"
        licenses = package / "licenses"
        licenses.mkdir(parents=True)
        (package / "artifact.bin").write_bytes(b"artifact")
        (licenses / "LICENSE.txt").write_text("license\n", encoding="utf-8")
        (package / "receipt.toml").write_text(
            'schema = "zero.third-party-receipt.v1"\n'
            'name = "component"\nversion = "version"\nrole = "support"\n'
            'upstream = "https://example.invalid/component"\ntag = "v1"\n'
            f'commit = "{"1" * 40}"\n'
            'checkout = "git clone ..."\nsubmodule_command = "git submodule update --init"\n'
            'submodule_scope = "direct"\n'
            '[artifact]\npath = "artifact.bin"\nsize = 8\n'
            f'sha256 = "{digest}"\n'
            '[build]\ncommand = "build"\n'
            '[verification]\nprofile = "test"\n'
            'evidence_grade = "unbound-local-observation"\n'
            'verified_at = "2026-08-25"\nenvironment = "host"\n'
            'evidence_scope = "unit fixture"\n'
            f'[submodules]\n"dependency" = "{"2" * 40}"\n'
            '[licenses]\nscope = "fixture"\n'
            '[licenses.components]\nfixture = { expression = "MIT", source = "LICENSE", '
            'source_paths = ["dependency"], '
            'files = ["licenses/LICENSE.txt"], '
            'sha256 = ["c0c56958ef8be5c1979366896b7e0c7206949a5aa2b23f51429c7f56b10990d3"], '
            'applicability = "fixture" }\n'
            '[licenses.notices]\n',
            encoding="utf-8",
        )

    def test_receipt_binds_artifact_and_license(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "PASS", result.observed)

    def test_receipt_rejects_artifact_hash_drift(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(root, digest="0" * 64)
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("artifact SHA-256 does not match receipt", str(result.observed))

    def test_receipt_rejects_license_hash_drift(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            (root / "third-party/component/version/licenses/LICENSE.txt").write_text(
                "changed\n", encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("declared license hash differs", str(result.observed))

    def test_receipt_rejects_undeclared_license_directory_file(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            (root / "third-party/component/version/licenses/ORPHAN.txt").write_text(
                "orphan\n", encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("license directory file is not declared", str(result.observed))

    def test_receipt_rejects_license_directory_symlinks(self) -> None:
        cases = {
            "file-alias": ("LICENSE.txt", False),
            "directory-alias": (".", True),
            "escape": ("../../artifact.bin", False),
            "dangling": ("missing.txt", False),
        }
        for name, (target, target_is_directory) in cases.items():
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                self._package(
                    root,
                    digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
                )
                (root / f"third-party/component/version/licenses/{name}").symlink_to(
                    target, target_is_directory=target_is_directory)
                result = run("check-third-party-receipts", CheckContext(root, 60))
                self.assertEqual(result.status, "FAIL")
                self.assertIn("license directory contains a symlink", str(result.observed))

    def test_receipt_rejects_license_root_symlinks(self) -> None:
        for target_scope in ("package", "external"):
            with self.subTest(target_scope=target_scope), \
                    tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                self._package(
                    root,
                    digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
                )
                package = root / "third-party/component/version"
                license_root = package / "licenses"
                target = (package / "real-licenses") if target_scope == "package" \
                    else (root / "external-licenses")
                license_root.rename(target)
                license_root.symlink_to(target, target_is_directory=True)
                result = run("check-third-party-receipts", CheckContext(root, 60))
                self.assertEqual(result.status, "FAIL")
                self.assertIn("licenses directory must not be a symlink",
                              str(result.observed))

    def test_receipt_rejects_declared_file_through_symlink_ancestor(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            package = root / "third-party/component/version"
            external = package / "real-licenses"
            external.mkdir()
            (package / "licenses/LICENSE.txt").rename(external / "LICENSE.txt")
            (package / "licenses/nested").symlink_to(external, target_is_directory=True)
            receipt = package / "receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                'licenses/LICENSE.txt', 'licenses/nested/LICENSE.txt'), encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("license directory contains a symlink", str(result.observed))

    def test_receipt_rejects_license_path_outside_bundle(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                'files = ["licenses/LICENSE.txt"]', 'files = ["artifact.bin"]').replace(
                'sha256 = ["c0c56958ef8be5c1979366896b7e0c7206949a5aa2b23f51429c7f56b10990d3"]',
                'sha256 = ["c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c"]'),
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("license path must be canonical under licenses/", str(result.observed))

    def test_receipt_rejects_artifact_license_role_overlap(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                'path = "artifact.bin"', 'path = "licenses/LICENSE.txt"').replace(
                'sha256 = "c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c"',
                'sha256 = "c0c56958ef8be5c1979366896b7e0c7206949a5aa2b23f51429c7f56b10990d3"'),
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("artifact and license roles overlap", str(result.observed))

    def test_receipt_rejects_component_notice_file_overlap(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8") +
                'duplicate = { source = "NOTICE", file = "licenses/LICENSE.txt", '
                'sha256 = "c0c56958ef8be5c1979366896b7e0c7206949a5aa2b23f51429c7f56b10990d3" }\n',
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("license file has multiple owners", str(result.observed))

    def test_receipt_rejects_unknown_schema_key(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                '[artifact]\n', 'unknown = true\n[artifact]\n'), encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("unknown", str(result.observed))

    def test_receipt_rejects_uncovered_submodule(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                '[licenses]\n', f'"uncovered" = "{"3" * 40}"\n[licenses]\n'),
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("submodule lacks license component coverage", str(result.observed))

    def test_receipt_rejects_duplicate_component_version(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c")
            source = root / "third-party/component/version"
            duplicate = root / "third-party/duplicate/version"
            shutil.copytree(source, duplicate)
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("duplicate component version", str(result.observed))

    def test_receipt_rejects_missing_or_selection(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c")
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                'expression = "MIT"', 'expression = "MIT OR Apache-2.0"'),
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("license selection does not match expression", str(result.observed))

    def test_receipt_rejects_duplicate_submodule_license_owner(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c")
            receipt = root / "third-party/component/version/receipt.toml"
            duplicate = ('duplicate = { expression = "MIT", source = "LICENSE", '
                'source_paths = ["dependency"], files = ["licenses/LICENSE.txt"], '
                'sha256 = ["c0c56958ef8be5c1979366896b7e0c7206949a5aa2b23f51429c7f56b10990d3"], '
                'applicability = "fixture" }\n')
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                '[licenses.notices]\n', duplicate + '[licenses.notices]\n'),
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("submodule has multiple license owners", str(result.observed))

    def test_receipt_rejects_legacy_pass_status(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c")
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8").replace(
                'evidence_grade = "unbound-local-observation"', 'status = "pass"'),
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("evidence_grade", str(result.observed))

    def _run_scaffold_mutation(self, mutation):
        root = Path(".").resolve()
        scaffold = (root / "scaffold.toml").resolve()
        original_read_text = Path.read_text

        def read_text(path, *args, **kwargs):
            text = original_read_text(path, *args, **kwargs)
            return mutation(text) if path.resolve() == scaffold else text

        with mock.patch.object(Path, "read_text", read_text):
            return run("check-third-party-receipts", CheckContext(root, 60))

    def _run_ovmf_receipt_mutation(self, mutation):
        root = Path(".").resolve()
        ovmf_root = (root / "third-party/ovmf").resolve()
        original_read_text = Path.read_text

        def read_text(path, *args, **kwargs):
            text = original_read_text(path, *args, **kwargs)
            resolved = path.resolve()
            if resolved.name == "receipt.toml" and resolved.is_relative_to(ovmf_root):
                return mutation(text)
            return text

        with mock.patch.object(Path, "read_text", read_text):
            return run("check-third-party-receipts", CheckContext(root, 60))

    def test_ovmf_receipt_requires_distribution_limitations(self) -> None:
        result = self._run_ovmf_receipt_mutation(
            lambda text: text.replace("[distribution]\n", "[removed-distribution]\n"))
        self.assertEqual(result.status, "FAIL")
        self.assertIn("OVMF distribution table has invalid fields", str(result.observed))

    def test_ovmf_scope_is_derived_from_canonical_path(self) -> None:
        result = self._run_ovmf_receipt_mutation(
            lambda text: text.replace('name = "edk2-ovmf"', 'name = "renamed-firmware"')
                .replace("[distribution]\n", "[removed-distribution]\n"))
        self.assertEqual(result.status, "FAIL")
        self.assertIn("receipt under third-party/ovmf must be named edk2-ovmf",
                      str(result.observed))
        self.assertIn("OVMF distribution table has invalid fields", str(result.observed))

    def test_ovmf_receipt_rejects_reproducibility_claim(self) -> None:
        result = self._run_ovmf_receipt_mutation(
            lambda text: text.replace("reproducible = false", "reproducible = true"))
        self.assertEqual(result.status, "FAIL")
        self.assertIn("OVMF reproducibility claim must remain false", str(result.observed))

    def test_ovmf_receipt_rejects_source_derived_claim(self) -> None:
        result = self._run_ovmf_receipt_mutation(
            lambda text: text.replace("source_derived = false", "source_derived = true"))
        self.assertEqual(result.status, "FAIL")
        self.assertIn("OVMF source-derived claim must remain false", str(result.observed))

    def test_ovmf_receipt_rejects_invalid_distribution_fields(self) -> None:
        cases = (
            ("artifact_origin = \"binary-origin-unverified\"",
             "artifact_origin = \"source-derived\"", "artifact origin"),
            ("artifact_license_coverage = \"incomplete\"",
             "artifact_license_coverage = \"complete\"", "artifact license coverage"),
            ("notice_coverage = \"incomplete\"",
             "notice_coverage = \"complete\"", "NOTICE coverage"),
            ("limitation = \"", "limitation = \"\" # ", "distribution limitation"),
        )
        for old, new, reason in cases:
            with self.subTest(reason=reason):
                result = self._run_ovmf_receipt_mutation(
                    lambda text, old=old, new=new: text.replace(old, new))
                self.assertEqual(result.status, "FAIL")
                self.assertIn(reason, str(result.observed))

    def test_ovmf_receipt_rejects_unknown_distribution_field(self) -> None:
        result = self._run_ovmf_receipt_mutation(
            lambda text: text.replace("[distribution]\n",
                                      "[distribution]\nunknown = true\n"))
        self.assertEqual(result.status, "FAIL")
        self.assertIn("OVMF distribution table has invalid fields", str(result.observed))

    def test_non_ovmf_receipt_rejects_distribution_table(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._package(
                root,
                digest="c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c",
            )
            receipt = root / "third-party/component/version/receipt.toml"
            receipt.write_text(receipt.read_text(encoding="utf-8") +
                '[distribution]\nartifact_origin = "binary-origin-unverified"\n',
                encoding="utf-8")
            result = run("check-third-party-receipts", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("distribution table is only supported for OVMF", str(result.observed))

    def test_receipt_rejects_undeclared_forward_debug_lane(self) -> None:
        result = self._run_scaffold_mutation(lambda text: text.replace(
            '[debug.host-registry-backend]\n',
            '[debug.host-registry-backend]\n'
            'ovmf_path = "third-party/ovmf/edk2-stable202608/OVMF_CODE_4M.fd"\n'))
        self.assertEqual(result.status, "FAIL")
        self.assertIn("host-registry-backend is not the receipt-declared forward lane",
                      str(result.observed))


class EarlyDirectMapMutationTests(unittest.TestCase):
    def _run_mutation(self, relative: str, old: str, new: str) -> object:
        root = Path(".").resolve()
        target = (root / relative).resolve()
        original_read_text = Path.read_text

        def read_text(path, *args, **kwargs):
            text = original_read_text(path, *args, **kwargs)
            return text.replace(old, new) if path.resolve() == target else text

        with mock.patch.object(Path, "read_text", read_text):
            return run("check-early-direct-map-source", CheckContext(root, 60))

    def test_rejects_removed_ancestor_nx(self) -> None:
        result = self._run_mutation("src/arch/x86_64/boot/early_pagetable.c",
            "if(ancestor_nx || (entry & PAGE_NX)) flags |= PAGE_NX;",
            "if(entry & PAGE_NX) flags |= PAGE_NX;")
        self.assertEqual(result.status, "FAIL")

    def test_rejects_removed_large_pat_conversion(self) -> None:
        result = self._run_mutation("src/arch/x86_64/boot/early_pagetable.c",
            "if(common_flags & PAGE_PAT_4K) large_flags |= PAGE_PAT_LARGE;", "")
        self.assertEqual(result.status, "FAIL")


class PublicHeaderMutationTests(unittest.TestCase):
    def _copy_public_headers(self, root: Path) -> Path:
        include = root / "include"
        shutil.copytree(Path("include/zero"), include / "zero")
        shutil.copytree(Path("include/service/experimental"),
                        include / "service/experimental")
        shutil.copyfile("LICENSE", root / "LICENSE")
        (root / "compliance").mkdir()
        shutil.copyfile("compliance/license-inventory.toml",
                        root / "compliance/license-inventory.toml")
        return include

    def test_rejects_non_mit_project_include(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            include = self._copy_public_headers(root)
            (include / "internal.h").write_text("#pragma once\n", encoding="utf-8")
            base = include / "zero/base.h"
            base.write_text(base.read_text(encoding="utf-8") +
                            '#include <internal.h>\n', encoding="utf-8")
            result = run("check-public-headers", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("non-MIT project header", str(result.observed))

    def test_mit_domain_is_the_confirmed_exact_allowlist(self) -> None:
        self.assertEqual(MIT_PUBLIC_HEADER_PATHS, (
            "include/zero/base.h",
            "include/zero/abi.h",
            "include/zero/experimental/construction.h",
            "include/zero/experimental/wait.h",
            "include/zero/experimental/memory_slice.h",
            "include/zero/experimental/endpoint.h",
            "include/zero/experimental/call.h",
            "include/zero/experimental/device.h",
            "include/zero/experimental/capability.h",
            "include/zero/experimental/memory_object.h",
            "include/zero/experimental/execution.h",
            "include/zero/experimental/clock.h",
            "include/zero/experimental/x86_64.h",
        ))

    def test_gpl_header_may_include_project_internal_header(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            include = self._copy_public_headers(root)
            (include / "internal.h").write_text("#pragma once\n", encoding="utf-8")
            runtime = include / "zero/runtime.h"
            runtime.write_text(runtime.read_text(encoding="utf-8") +
                               '#include <internal.h>\n', encoding="utf-8")
            result = run("check-public-headers", CheckContext(root, 60))
            include_failures = [item for item in result.observed["failures"]
                                if item["language"] == "include-domain"]
            self.assertEqual(include_failures, [])

    def test_rejects_mit_header_symlink(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            include = self._copy_public_headers(root)
            target = include / "internal.h"
            target.write_text("#pragma once\n", encoding="utf-8")
            base = include / "zero/base.h"
            base.unlink()
            base.symlink_to(target)
            result = run("check-public-headers", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("non-symlink regular file", str(result.observed))

    def test_rejects_mit_header_symlink_ancestor(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._copy_public_headers(root)
            real_zero = root / "real-zero"
            (root / "include/zero").rename(real_zero)
            (root / "include/zero").symlink_to(real_zero, target_is_directory=True)
            result = run("check-public-headers", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("non-symlink regular file", str(result.observed))

    def test_rejects_root_notice_allowlist_drift(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._copy_public_headers(root)
            notice = root / "LICENSE"
            notice.write_text(notice.read_text(encoding="utf-8").replace(
                "include/zero/experimental/device.h",
                "include/zero/experimental/device.h\ninclude/zero/runtime.h"),
                encoding="utf-8")
            result = run("check-public-headers", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("root licensing notice differs", str(result.observed))

    def test_rejects_root_notice_license_semantic_drift(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self._copy_public_headers(root)
            notice = root / "LICENSE"
            notice.write_text(notice.read_text(encoding="utf-8").replace(
                "are licensed under the MIT License",
                "are not licensed under the MIT License"), encoding="utf-8")
            result = run("check-public-headers", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("root licensing notice differs", str(result.observed))

    def test_rejects_zero_bit64_value_drift(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            include = self._copy_public_headers(root)
            base = include / "zero/base.h"
            base.write_text(base.read_text(encoding="utf-8")
                .replace("(UINT64_C(1) << (n))", "(UINT64_C(1) << ((n) & 31))")
                .replace("(1 << (n))", "(1 << ((n) & 31))"), encoding="utf-8")
            result = run("check-public-headers", CheckContext(root, 60))
            self.assertEqual(result.status, "FAIL")

class UserspaceScopeTests(unittest.TestCase):
    """check-userspace-scope 必须真的会红，否则“划定界限”只是文档口号。"""

    def test_unregistered_directory_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("init", "root_template", "runtime", "integration", "service"):
                (root / "user" / name).mkdir(parents=True)
            self.assertEqual(run("check-userspace-scope", CheckContext(root, 10)).status, "PASS")
            (root / "user" / "playground").mkdir()
            result = run("check-userspace-scope", CheckContext(root, 10))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("user/playground is not registered", result.failure_reason or "")

    def test_missing_registered_directory_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("init", "root_template", "runtime", "integration", "service"):
                (root / "user" / name).mkdir(parents=True)
            self.assertEqual(run("check-userspace-scope", CheckContext(root, 10)).status, "PASS")
            (root / "user" / "root_template").rmdir()
            result = run("check-userspace-scope", CheckContext(root, 10))
            self.assertEqual(result.status, "FAIL")
            self.assertIn("registers missing user/root_template", result.failure_reason or "")


class ServiceHeaderOwnershipTests(unittest.TestCase):
    """`<service/...>` 是 userspace policy ABI；Kernel 闭包一旦包含它，就说明内核认识了
    某个用户态协议。判据由 check-production-includes 承担，这里只固定它的两个方向。"""

    @staticmethod
    def _root(directory: str) -> Path:
        root = Path(directory)
        (root / "include/third-party/musl").mkdir(parents=True)
        (root / "include/third-party/musl/COPYRIGHT").write_text("permission notice\n")
        (root / "include/third-party/nanoprintf.h").write_text("Zero-Clause BSD\n")
        return root

    def test_kernel_translation_unit_may_not_include_service_header(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = self._root(directory)
            (root / "src/kernel").mkdir(parents=True)
            (root / "src/kernel/probe.c").write_text("#include <service/experimental/spawn.h>\n")
            result = run("check-production-includes", CheckContext(root, 10))
            self.assertEqual(result.status, "FAIL")
            reasons = [item["reason"] for item in result.observed["violations"]]
            self.assertIn("service header outside userspace/test owner", reasons)

    def test_userspace_owner_may_include_service_header(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = self._root(directory)
            (root / "user/service").mkdir(parents=True)
            (root / "user/service/probe.c").write_text("#include <service/experimental/spawn.h>\n")
            self.assertEqual(run("check-production-includes", CheckContext(root, 10)).status, "PASS")


if __name__ == "__main__":
    unittest.main()
