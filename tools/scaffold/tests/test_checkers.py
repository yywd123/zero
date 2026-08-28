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
    _c_struct_layout_map,
    _c_struct_declarations,
    _c_struct_tag_occurrences,
    _c_symbol_owner_map,
    _c_typedef_alias_occurrences,
    _confirmed_third_party_rule_violations,
    _declared_c_symbol_occurrences,
    _declared_c_symbols,
    _declared_nasm_symbol_occurrences,
    _inventory_identity_digest,
    _numeric_symbol_map,
    _path_set_digest,
    _post_cutover_history_violations,
    _spdx_annotation_violations,
    _index_supporting_path_digest,
    _supporting_path_digest,
    _strip_nasm_comments,
    _strip_c_comments,
    run,
)


class CDefinitionParsingTests(unittest.TestCase):
    def test_comment_only_definitions_are_ignored(self) -> None:
        values, duplicates = _numeric_symbol_map(
            "/* #define ABI_FAKE 1U */\n#define ABI_REAL 2U\n// #define ABI_OTHER 3U\n",
            r"#define\s+(ABI_[A-Z0-9_]+)\s+([0-9]+)U",
        )
        self.assertEqual(values, {"ABI_REAL": 2})
        self.assertEqual(duplicates, set())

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
        evidence["uacpi"]["current_license_expression"] = "GPL-3.0-only"
        self.assertIn(
            "confirmed third-party evidence changed: uacpi",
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

    def test_duplicate_active_definitions_are_reported(self) -> None:
        values, duplicates = _numeric_symbol_map(
            "#define ABI_VALUE 1U\n#define ABI_VALUE 1U\n",
            r"#define\s+(ABI_[A-Z0-9_]+)\s+([0-9]+)U",
        )
        self.assertEqual(values, {"ABI_VALUE": 1})
        self.assertEqual(duplicates, {"ABI_VALUE"})

    def test_struct_layout_ignores_comments_and_preserves_fields(self) -> None:
        layouts, duplicates = _c_struct_layout_map(
            "/* typedef struct fake { uint32_t bad; } wire_fake_t; */\n"
            "typedef struct real { uint16_t kind; uint8_t data[4]; } wire_real_t;\n",
            "wire_",
        )
        self.assertEqual(layouts, {"wire_real_t": ("uint16_t kind", "uint8_t data[4]")})
        self.assertEqual(duplicates, set())

    def test_symbol_family_rejects_symbolic_extras_and_duplicates(self) -> None:
        symbols, duplicates = _declared_c_symbols(
            "#define ABI_ONE 1U\n#define ABI_ALIAS ABI_ONE\n"
            "#define ABI_ONE 1U\n/* #define ABI_COMMENTED 2U */\n",
            "ABI_",
        )
        self.assertEqual(symbols, {"ABI_ONE", "ABI_ALIAS"})
        self.assertEqual(duplicates, {"ABI_ONE"})

    def test_symbol_family_includes_implicit_enum_members(self) -> None:
        symbols, duplicates = _declared_c_symbols(
            "enum values { ABI_ONE = 1, ABI_TWO, ABI_THREE = ABI_TWO + 1, };\n",
            "ABI_",
        )
        self.assertEqual(symbols, {"ABI_ONE", "ABI_TWO", "ABI_THREE"})
        self.assertEqual(duplicates, set())

    def test_cross_header_symbol_owners_preserve_duplicate_occurrences(self) -> None:
        owners = _c_symbol_owner_map({
            Path("one.h"): "#define ABI_ONE 1U\n#define ABI_ONE 1U\n",
            Path("two.h"): "enum values { ABI_ONE = 1, ABI_TWO, };\n",
        }, "ABI_")
        self.assertEqual(
            owners,
            {"ABI_ONE": [Path("one.h"), Path("one.h"), Path("two.h")],
             "ABI_TWO": [Path("two.h")]},
        )

    def test_anonymous_struct_layout_is_included(self) -> None:
        layouts, duplicates = _c_struct_layout_map(
            "typedef struct { uint32_t value; } wire_record_t;\n",
            "wire_",
        )
        self.assertEqual(layouts, {"wire_record_t": ("uint32_t value",)})
        self.assertEqual(duplicates, set())

    def test_struct_inventory_exposes_anonymous_and_forward_alias_bypasses(self) -> None:
        declarations, forward_aliases = _c_struct_declarations(
            "typedef struct { uint32_t value; } wire_record_t;\n"
            "typedef struct existing_tag wire_alias_t;\n"
            "typedef struct wire_hidden { uint16_t value; } unrelated_t;\n",
            "wire_",
        )
        self.assertEqual(
            declarations,
            {(None, "wire_record_t"), ("wire_hidden", "unrelated_t")},
        )
        self.assertEqual(forward_aliases, {"wire_alias_t"})

    def test_typedef_inventory_includes_function_pointer_and_array_aliases(self) -> None:
        aliases = _c_typedef_alias_occurrences(
            "typedef uint8_t wire_bytes_t[16];\n"
            "typedef int (*wire_callback_t)(int);\n"
            "typedef struct wire_record { uint32_t value; } wire_record_t;\n"
            "uint32_t wire_not_a_typedef_t;\n",
            "wire_",
        )
        self.assertEqual(
            aliases,
            ["wire_callback_t", "wire_bytes_t", "wire_record_t"],
        )

    def test_nasm_comment_only_contract_tokens_are_ignored(self) -> None:
        active = _strip_nasm_comments(
            "; %define ABI_FAKE 1\n%define ABI_REAL 2 ; ABI_FAKE\n")
        self.assertNotIn("ABI_FAKE", active)
        self.assertIn("%define ABI_REAL 2", active)

    def test_disabled_definitions_are_ignored_and_nasm_variants_are_owned(self) -> None:
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "%:if (0)\n#define ABI_DEAD 1\n%:endif\n#define ABI_LIVE 2\n", "ABI_"),
            ["ABI_LIVE"],
        )
        self.assertEqual(
            _declared_nasm_symbol_occurrences(
                "%if (0)\n%xdefine ABI_DEAD 1\n%endif\n%ixdefine ABI_LIVE 2\n%assign ABI_SLOT 3\n%defalias ABI_ALIAS ABI_LIVE\n",
                "ABI_",
            ),
            ["ABI_LIVE", "ABI_SLOT", "ABI_ALIAS"],
        )
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "#if 0\n#define ABI_DEAD 1\n#elif 1\n#define ABI_LIVE 2\n#else\n#define ABI_ELSE 3\n#endif\n",
                "ABI_",
            ),
            ["ABI_LIVE"],
        )
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "#if 1\n#define ABI_FIRST 1\n#elif MAYBE\n#define ABI_MAYBE 2\n#else\n#define ABI_ELSE 3\n#endif\n",
                "ABI_",
            ),
            ["ABI_FIRST"],
        )
        self.assertEqual(
            _declared_c_symbol_occurrences(
                "%:if MAYBE\n#define ABI_MAYBE 1\n%:elif 0\n#define ABI_DEAD 2\n%:elif 1\n#define ABI_FALLBACK 3\n%:else\n#define ABI_ELSE 4\n%:endif\n",
                "ABI_",
            ),
            ["ABI_MAYBE", "ABI_FALLBACK"],
        )
        self.assertEqual(
            _declared_nasm_symbol_occurrences(
                "%if MAYBE\n%define ABI_MAYBE 1\n%elif 0\n%define ABI_DEAD 2\n%elif 1\n%define ABI_FALLBACK 3\n%else\n%define ABI_ELSE 4\n%endif\n",
                "ABI_",
            ),
            ["ABI_MAYBE", "ABI_FALLBACK"],
        )

    def test_comment_strippers_preserve_quoted_markers_and_c_continuations(self) -> None:
        c_active = _strip_c_comments(
            'const char *url = "https://example/old"; // fake \\\n'
            '#define ABI_COMMENTED 1\n#define ABI_REAL 2\n')
        self.assertIn('"https://example/old"', c_active)
        self.assertNotIn("ABI_COMMENTED", c_active)
        self.assertIn("ABI_REAL", c_active)
        nasm_active = _strip_nasm_comments(
            'db "value;still-data", `also;data`, 0 ; retired-token\n'
            "db 'raw\\'; hidden-token\nmov eax, 1\n")
        self.assertIn('"value;still-data"', nasm_active)
        self.assertIn('`also;data`', nasm_active)
        self.assertNotIn("retired-token", nasm_active)
        self.assertNotIn("hidden-token", nasm_active)
        split_comment = _strip_c_comments(
            "/\\\n/ hidden\n#define ABI_REAL 1\n")
        self.assertNotIn("hidden", split_comment)
        self.assertIn("ABI_REAL", split_comment)

    def test_struct_tag_inventory_includes_standalone_tags(self) -> None:
        tags = _c_struct_tag_occurrences(
            "struct wire_forward;\n"
            "typedef struct wire_record { uint32_t value; } wire_record_t;\n",
            "wire_",
        )
        self.assertEqual(tags, ["wire_forward", "wire_record"])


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

    def test_receipt_rejects_forward_release_override(self) -> None:
        result = self._run_scaffold_mutation(lambda text: text.replace(
            '[release.milestone]\n',
            '[release.milestone]\novmf_path = "third-party/ovmf/edk2-stable202608/OVMF_CODE_4M.fd"\n'))
        self.assertEqual(result.status, "FAIL")
        self.assertIn("release.milestone is not receipt-owned baseline OVMF",
                      str(result.observed))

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

class AbiNamespaceMutationTests(unittest.TestCase):
    def _run_with_mutations(self, mutations) -> object:
        root = Path(".").resolve()
        normalized = {path.resolve(): mutation for path, mutation in mutations.items()}
        original_read_text = Path.read_text
        original_read_bytes = Path.read_bytes

        def read_text(path, *args, **kwargs):
            text = original_read_text(path, *args, **kwargs)
            mutation = normalized.get(path.resolve())
            return mutation(text) if mutation else text

        def read_bytes(path, *args, **kwargs):
            data = original_read_bytes(path, *args, **kwargs)
            mutation = normalized.get(path.resolve())
            return mutation(data.decode()).encode() if mutation else data

        with mock.patch.object(Path, "read_text", read_text), mock.patch.object(
                Path, "read_bytes", read_bytes):
            return run("check-abi-namespace", CheckContext(root, 60))

    def test_comment_only_contract_and_retired_tokens_are_inert(self) -> None:
        root = Path(".").resolve()
        result = self._run_with_mutations({
            root / "include/zero/abi.h": lambda text: text +
                "\n/* SYSCALL_WAIT_TOKEN_CREATE */\n",
            root / "src/service/native_image.c": lambda text: text +
                "\n// " + "native_image" + "_v1\n",
        })
        self.assertEqual(result.status, "PASS", result.failure_reason)

    def test_literal_and_comment_spoofs_do_not_satisfy_contracts(self) -> None:
        root = Path(".").resolve()
        construction_token = "#define ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC 0x5a425354U"
        nasm_token = "%define SERIAL_TX_MAGIC 0x5854535a"
        result = self._run_with_mutations({
            root / "include/zero/experimental/construction.h":
                lambda text: text.replace(
                    construction_token, f"/* {construction_token} */") +
                f'\nstatic const char *spoof = "{construction_token}";\n',
            root / "include/service/experimental/registry_worker.h":
                lambda text: text.replace(
                    "REGISTRY_WORKER_FAILED = 3,",
                    "WORKER_PADDING = 3,\n\tREGISTRY_WORKER_FAILED,") +
                '\nstatic const char *spoof = "REGISTRY_WORKER_FAILED = 3";\n',
            root / "src/arch/x86_64/bin/production_init.nasm":
                lambda text: text.replace(nasm_token, "").replace(
                    "cmp r12d, 2", "cmp r12d, 9", 1) +
                f"\ndb 'raw\\'; {nasm_token}\n",
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Construction registered identity changed", result.failure_reason or "")
        self.assertIn("Registry Worker internal symbol family is not closed",
                      result.failure_reason or "")
        self.assertIn("production init NASM contract value drifted",
                      result.failure_reason or "")
        self.assertIn("Registry child role mapping drifted: role=2",
                      result.failure_reason or "")

    def test_global_symbol_and_wire_type_bypasses_are_rejected(self) -> None:
        root = Path(".").resolve()
        result = self._run_with_mutations({
            root / "include/zero/experimental/device.h": lambda text: text +
                "\n# define ZERO_EXPERIMENTAL_DEVICE_RECORD_EXTRA SOME_SYMBOL\n"
                "%:define ZERO_EXPERIMENTAL_DEVICE_RECORD_DIGRAPH SOME_SYMBOL\n",
            root / "include/zero/experimental/wait.h": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY UINT16_C(1)\n",
            root / "src/service/registry/registry_internal.h": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_DEVICE_RECORD_CROSS_HEADER SOME_SYMBOL\n"
                "#define SPAWN_EXTRA SOME_SYMBOL\n"
                "#define REGISTRY_WORKER_OK 0\n",
            root / "src/service/native_image.c": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH 1U\n",
            root / "unittests/main.c": lambda text: text +
                "\n#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH 1U\n",
            root / "include/zero/experimental/native_image.h": lambda text: text +
                "\ntypedef struct zero_experimental_native_image_extra { uint32_t value; } "
                "zero_experimental_native_image_extra_t;\n",
            root / "include/zero/experimental/registry_wire.h": lambda text: text +
                "\ntypedef int (*zero_experimental_registry_wire_v1_callback_t)(int);\n"
                "typedef uint32_t zero_experimental_registry_wire_v1_word;\n"
                "struct zero_experimental_registry_wire_v1_hidden;\n",
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Device public symbol family is not closed", result.failure_reason or "")
        self.assertIn("Device registered symbols lack unique global owners",
                      result.failure_reason or "")
        self.assertIn("Device global symbol family is not closed",
                      result.failure_reason or "")
        self.assertIn("registered global symbol family is not closed: SPAWN_",
                      result.failure_reason or "")
        self.assertIn("Registry Worker internal symbols lack designated owners",
                      result.failure_reason or "")
        self.assertIn("Native Image public symbol family lacks unique global owners",
                      result.failure_reason or "")
        self.assertIn("registered contract header digest changed: include/zero/experimental/native_image.h",
                      result.failure_reason or "")
        self.assertIn("Registry Wire public layout inventory is not closed",
                      result.failure_reason or "")

    def test_disabled_and_registry_worker_contract_bypasses_are_rejected(self) -> None:
        root = Path(".").resolve()
        construction_token = "#define ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC 0x5a425354U"
        result = self._run_with_mutations({
            root / "include/zero/experimental/construction.h":
                lambda text: text.replace(
                    construction_token, f"#if 0\n{construction_token}\n#endif"),
            root / "include/service/experimental/registry_worker.h":
                lambda text: text.replace("uint64_t endpoint_handle", "uint32_t endpoint_handle"),
            root / "src/arch/x86_64/bin/production_init.nasm":
                lambda text: text.replace(
                    "cmp r12d, 6\n\tjne .registry_exit_ok",
                    "cmp r12d, 5\n\tjne .registry_exit_ok").replace(
                    "cmp r12d, 7\n\tjne .registry_serial_payload_final",
                    "%if 0\n\tcmp r12d, 7\n\tjne .registry_serial_payload_final\n%endif"),
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Construction registered identity changed", result.failure_reason or "")
        self.assertIn("registered contract header digest changed: include/service/experimental/registry_worker.h",
                      result.failure_reason or "")
        self.assertIn("Registry Worker public layout inventory is not closed",
                      result.failure_reason or "")
        self.assertIn("Registry child secondary role mapping drifted: role=7",
                      result.failure_reason or "")
        self.assertIn("Registry child secondary role mapping drifted: role=6",
                      result.failure_reason or "")

    def test_ordinary_declaration_cannot_spoof_missing_typedef(self) -> None:
        root = Path(".").resolve()
        alias = "zero_experimental_registry_wire_v1_opcode_t"
        result = self._run_with_mutations({
            root / "include/zero/experimental/registry_wire.h":
                lambda text: text.replace(f"}} {alias};", f"}};\nuint32_t {alias};"),
        })
        self.assertEqual(result.status, "FAIL")
        self.assertIn("Registry Wire public layout inventory is not closed",
                      result.failure_reason or "")


class ProductionOracleConditionTests(unittest.TestCase):
    def _context(self) -> CheckContext:
        return CheckContext(Path(".").resolve(), 60)

    def _runner(self, extra: str = "") -> str:
        return (
            'MARKERS = {\n'
            '    "ready": "zero: production init ready",\n'
            '    "lifecycle": "zero: production lifecycle verified",\n'
            '}\n'
            '_validate_failure_dump(...)\n'
            '    "panic: production init exited: status=1 reason=1"\n'
            'required_vtd = ("guest.dmar parsed=1", '
            '"guest.iommu implementation=deny-all state=active", '
            '"guest.vtd_plan state=active")\n'
            + extra
        )

    def _scaffold(self, records: list[str]) -> str:
        lines = ["schema = \"scaffold.config.v1\""]
        for index, record in enumerate(records):
            lines.append(
                f"[debug.production-{index}-smoke.conditions.c{index}]\n"
                f"source = \"fatal.dump\"\n"
                f"parser = \"dump-text.v1\"\n"
                f"section = \"zero.dump.ring.v1\"\n"
                f"record = \"{record}\"\n"
                f"match_policy = \"greater-than\"\n"
                f"match_data = 0\n"
            )
        return "\n".join(lines)

    @mock.patch("checkers.tomllib.loads")
    @mock.patch("checkers.Path.read_text")
    def test_all_evidence_tokens_are_declared(self, read_text, loads) -> None:
        read_text.return_value = self._runner()
        loads.return_value = {
            "debug": {
                "production-0-smoke": {"conditions": {"c0": {
                    "parser": "dump-text.v1", "record": "zero: production init ready",
                }, "c1": {"record": "zero: production lifecycle verified"},
                "c2": {"record": "panic: production init exited: status=1 reason=1"},
                "c3": {"record": "guest.dmar parsed=1"},
                "c4": {"record": "guest.iommu implementation=deny-all state=active"},
                "c5": {"record": "guest.vtd_plan state=active"},
                "c6": {"record": "profile=generic"},
                "c7": {"record": "profile=device-acceptance"}}},
            },
        }
        result = run("check-production-oracle-conditions", self._context())
        self.assertEqual(result.status, "PASS")

    @mock.patch("checkers.tomllib.loads")
    @mock.patch("checkers.Path.read_text")
    def test_undeclared_evidence_token_fails(self, read_text, loads) -> None:
        read_text.return_value = self._runner(
            '    "guest.vtd_receipt state=active"\n')
        loads.return_value = {
            "debug": {"production-0-smoke": {"conditions": {"c0": {
                "parser": "dump-text.v1", "record": "zero: production init ready",
            }}}},
        }
        result = run("check-production-oracle-conditions", self._context())
        self.assertEqual(result.status, "FAIL")
        self.assertIn("guest.vtd_receipt state=active",
                      result.observed.get("undeclared", []))


if __name__ == "__main__":
    unittest.main()
