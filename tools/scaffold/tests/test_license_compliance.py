from __future__ import annotations

import io
import hashlib
import json
import subprocess
import sys
import tarfile
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from license_compliance import (
    FixtureMember,
    L4FixtureArtifacts,
    L4FixtureSpec,
    _require_index_paths_match_worktree,
    build_source_license_closure,
    generate_l4_fixture,
    verify_l4_fixture,
)


class LicenseComplianceFixtureTests(unittest.TestCase):
    def setUp(self) -> None:
        self.project_source = FixtureMember(
            path="src/kernel.c", kind="source", content=b"int kernel(void) { return 0; }\n",
            license_expression="GPL-3.0-only", copyright_text="Copyright Zero",
            provenance_owners=("zero-project",),
        )
        self.third_party = FixtureMember(
            path="include/third-party/nanoprintf.h", kind="third-party-source",
            content=b"/* upstream */\n", license_expression="0BSD",
            upstream_license_expression="0BSD OR Unlicense",
            copyright_text="nanoprintf upstream", provenance_owners=("nanoprintf",),
            notice="The upstream Zero-Clause BSD option is selected.",
            local_modification="NPF_FORCE_INLINE to NPF_NOINLINE",
            patch_path="patches/nanoprintf.patch",
            source_reference="nanoprintf@2e5ce699db2e4109c215a33885e104cb4d6c3ea1",
        )
        self.patch = FixtureMember(
            path="patches/nanoprintf.patch", kind="patch", content=b"diff --git a b\n",
            license_expression="GPL-3.0-only", copyright_text="Copyright Zero",
            provenance_owners=("zero-project",),
        )
        self.instructions = FixtureMember(
            path="BUILDING.md", kind="build-instruction", content=b"make release\n",
            license_expression="GPL-3.0-only", copyright_text="Copyright Zero",
            provenance_owners=("zero-project",),
        )
        self.license_text = FixtureMember(
            path="LICENSES/GPL-3.0-only.txt", kind="license-text", content=b"GPL text\n",
            license_expression="not-applicable-verbatim-license-text",
            copyright_text="Free Software Foundation", provenance_owners=("standard-license",),
            covered_license_expressions=("GPL-3.0-only",),
        )
        self.third_party_license_text = FixtureMember(
            path="LICENSES/0BSD.txt", kind="license-text", content=b"0BSD text\n",
            license_expression="not-applicable-verbatim-license-text",
            copyright_text="nanoprintf upstream", provenance_owners=("nanoprintf",),
            covered_license_expressions=("0BSD",),
        )
        self.artifact = FixtureMember(
            path="output/zero.efi", kind="artifact", content=b"EFI",
            license_expression="GPL-3.0-only", copyright_text="Copyright Zero",
            provenance_owners=("zero-build",), source_derived=True,
            source_paths=("src/kernel.c", "include/third-party/nanoprintf.h",
                          "patches/nanoprintf.patch", "BUILDING.md",
                          "LICENSES/GPL-3.0-only.txt"),
        )
        self.spec = L4FixtureSpec(
            members=(self.project_source, self.third_party, self.patch,
                     self.instructions, self.license_text,
                     self.third_party_license_text, self.artifact),
            build_instruction_paths=("BUILDING.md",),
            license_text_paths=("LICENSES/GPL-3.0-only.txt", "LICENSES/0BSD.txt"),
            conveyance_route="direct-source-bundle",
            expected_artifact_sources=((self.artifact.path, self.artifact.source_paths),),
            expected_material_sha256=tuple(
                (member.path, hashlib.sha256(member.content).hexdigest())
                for member in (self.patch, self.instructions, self.license_text,
                               self.third_party_license_text)),
            expected_source_references=((
                self.third_party.path, str(self.third_party.source_reference)),),
        )

    def test_fixture_is_deterministic_and_explicitly_not_a_release(self) -> None:
        first = generate_l4_fixture(self.spec)
        second = generate_l4_fixture(self.spec)
        self.assertEqual(first, second)
        self.assertEqual(verify_l4_fixture(self.spec, first), [])
        result = json.loads(first.result)
        self.assertEqual(result["publication"], "not-release")
        self.assertFalse(result["formal_distribution_release"])
        self.assertIsNone(result["distribution_release_manifest"])
        self.assertIn(b"NOT A RELEASE", first.notice)
        self.assertIn(b"/spdx/test-fixture/", first.sbom)
        with tarfile.open(fileobj=io.BytesIO(first.source_bundle), mode="r:") as archive:
            self.assertEqual(archive.getnames(), [
                "BUILDING.md", "LICENSES/0BSD.txt", "LICENSES/GPL-3.0-only.txt",
                "include/third-party/nanoprintf.h", "patches/nanoprintf.patch",
                "src/kernel.c",
            ])

    def test_third_party_notice_and_selected_branch_are_required(self) -> None:
        missing_notice = replace(self.third_party, notice=None)
        with self.assertRaisesRegex(ValueError, "third-party NOTICE is missing"):
            generate_l4_fixture(replace(
                self.spec, members=(self.project_source, missing_notice, self.patch,
                                    self.instructions, self.license_text,
                                    self.third_party_license_text, self.artifact)))
        wrong_branch = replace(self.third_party, license_expression="MIT")
        with self.assertRaisesRegex(ValueError, "not an upstream branch"):
            generate_l4_fixture(replace(
                self.spec, members=(self.project_source, wrong_branch, self.patch,
                                    self.instructions, self.license_text,
                                    self.third_party_license_text, self.artifact)))
        with self.assertRaisesRegex(ValueError, "source reference is missing"):
            generate_l4_fixture(replace(
                self.spec,
                members=(self.project_source, replace(self.third_party, source_reference=None),
                         self.patch, self.instructions, self.license_text,
                         self.third_party_license_text, self.artifact)))

    def test_patch_build_instructions_and_gpl_route_are_required(self) -> None:
        missing_patch = replace(self.third_party, patch_path="patches/missing.patch")
        with self.assertRaisesRegex(ValueError, "patch is unavailable"):
            generate_l4_fixture(replace(
                self.spec, members=(self.project_source, missing_patch, self.patch,
                                    self.instructions, self.license_text,
                                    self.third_party_license_text, self.artifact)))
        with self.assertRaisesRegex(ValueError, "lacks build instructions"):
            generate_l4_fixture(replace(
                self.spec, build_instruction_paths=(),
                expected_material_sha256=tuple(
                    item for item in self.spec.expected_material_sha256
                    if item[0] != self.instructions.path)))
        with self.assertRaisesRegex(ValueError, "lacks a conveyance route"):
            generate_l4_fixture(replace(self.spec, conveyance_route="not-applicable"))
        with self.assertRaisesRegex(ValueError, "lacks an offer"):
            generate_l4_fixture(replace(self.spec, conveyance_route="written-offer"))
        omitted_patch = replace(
            self.artifact,
            source_paths=tuple(path for path in self.artifact.source_paths
                               if path != self.patch.path),
        )
        with self.assertRaisesRegex(ValueError, "omits local patch"):
            generate_l4_fixture(replace(
                self.spec, members=self.spec.members[:-1] + (omitted_patch,),
                expected_artifact_sources=((omitted_patch.path, omitted_patch.source_paths),)))

    def test_exact_artifact_closure_and_each_license_text_are_required(self) -> None:
        incomplete = replace(self.artifact, source_paths=self.artifact.source_paths[1:])
        with self.assertRaisesRegex(ValueError, "differs from expectation"):
            generate_l4_fixture(replace(
                self.spec, members=self.spec.members[:-1] + (incomplete,)))
        with self.assertRaisesRegex(ValueError, "selected license text"):
            generate_l4_fixture(replace(
                self.spec,
                members=tuple(member for member in self.spec.members
                              if member != self.third_party_license_text),
                license_text_paths=("LICENSES/GPL-3.0-only.txt",),
                expected_material_sha256=tuple(
                    item for item in self.spec.expected_material_sha256
                    if item[0] != self.third_party_license_text.path)))
        no_source = replace(
            self.artifact,
            source_paths=("patches/nanoprintf.patch", "BUILDING.md",
                          "LICENSES/GPL-3.0-only.txt"),
        )
        with self.assertRaisesRegex(ValueError, "has no source"):
            generate_l4_fixture(replace(
                self.spec, members=self.spec.members[:-1] + (no_source,),
                expected_artifact_sources=((no_source.path, no_source.source_paths),)))

    def test_offer_and_installation_information_are_identity_bound(self) -> None:
        first = generate_l4_fixture(replace(
            self.spec, conveyance_route="written-offer", source_offer="offer A"))
        second = generate_l4_fixture(replace(
            self.spec, conveyance_route="written-offer", source_offer="offer B"))
        self.assertNotEqual(first.result, second.result)
        installed = generate_l4_fixture(replace(
            self.spec, installation_information_required=True,
            installation_information="install A"))
        self.assertNotEqual(installed.result, generate_l4_fixture(self.spec).result)
        not_required = generate_l4_fixture(replace(
            self.spec, installation_information="install A"))
        self.assertNotEqual(installed.result, not_required.result)

    def test_member_owner_and_external_source_reference_are_identity_bound(self) -> None:
        changed_owner = replace(self.project_source, provenance_owners=("other-owner",))
        changed = generate_l4_fixture(replace(
            self.spec, members=(changed_owner, *self.spec.members[1:])))
        self.assertNotEqual(changed.result, generate_l4_fixture(self.spec).result)
        external = FixtureMember(
            path="firmware.bin", kind="external-binary", content=b"firmware",
            license_expression="BSD-2-Clause", copyright_text="upstream",
            provenance_owners=("external-firmware",), notice="External firmware.",
            source_reference="https://example.invalid/source-a",
        )
        first = generate_l4_fixture(replace(
            self.spec, members=self.spec.members + (external,),
            expected_source_references=self.spec.expected_source_references + (
                (external.path, str(external.source_reference)),)))
        changed_external = replace(
            external, source_reference="https://example.invalid/source-b")
        second = generate_l4_fixture(replace(
            self.spec, members=self.spec.members + (changed_external,),
            expected_source_references=self.spec.expected_source_references + (
                (changed_external.path, str(changed_external.source_reference)),)))
        self.assertNotEqual(first.result, second.result)

    def test_external_binary_cannot_claim_source_derived(self) -> None:
        external = FixtureMember(
            path="firmware.bin", kind="external-binary", content=b"firmware",
            license_expression="BSD-2-Clause", copyright_text="upstream",
            provenance_owners=("external-firmware",), notice="External firmware.",
            source_derived=True, source_reference="https://example.invalid/source",
        )
        with self.assertRaisesRegex(ValueError, "cannot be source-derived"):
            generate_l4_fixture(replace(self.spec, members=self.spec.members + (external,)))

    def test_non_gpl_third_party_source_still_requires_license_text(self) -> None:
        source = replace(
            self.third_party, upstream_license_expression="MIT", license_expression="MIT",
            local_modification="none", patch_path=None)
        artifact = replace(
            self.artifact, license_expression="MIT",
            source_paths=(source.path, self.instructions.path))
        spec = L4FixtureSpec(
            members=(source, self.instructions, artifact),
            build_instruction_paths=(self.instructions.path,), license_text_paths=(),
            conveyance_route="not-applicable",
            expected_artifact_sources=((artifact.path, artifact.source_paths),),
            expected_material_sha256=((
                self.instructions.path,
                hashlib.sha256(self.instructions.content).hexdigest()),),
            expected_source_references=((source.path, str(source.source_reference)),),
        )
        with self.assertRaisesRegex(ValueError, "selected license text"):
            generate_l4_fixture(spec)

    def test_one_provenance_owner_and_no_formal_release_claim_are_required(self) -> None:
        duplicate_owner = replace(self.artifact, provenance_owners=("a", "b"))
        with self.assertRaisesRegex(ValueError, "one provenance owner"):
            generate_l4_fixture(replace(
                self.spec, members=self.spec.members[:-1] + (duplicate_owner,)))
        with self.assertRaisesRegex(ValueError, "cannot claim a formal distribution release"):
            generate_l4_fixture(replace(self.spec, formal_distribution_release=True))

    def test_checker_rejects_mutated_fixture_artifacts(self) -> None:
        artifacts = generate_l4_fixture(self.spec)
        mutated = L4FixtureArtifacts(
            artifacts.notice, artifacts.sbom + b" ", artifacts.source_bundle, artifacts.result)
        self.assertEqual(verify_l4_fixture(self.spec, mutated), [
            "L4 fixture sbom differs from the canonical projection",
        ])

    def test_controlled_material_identity_rejects_empty_or_mutated_content(self) -> None:
        empty_instruction = replace(self.instructions, content=b"")
        with self.assertRaisesRegex(ValueError, "material identity changed"):
            generate_l4_fixture(replace(
                self.spec,
                members=(self.project_source, self.third_party, self.patch,
                         empty_instruction, self.license_text,
                         self.third_party_license_text, self.artifact)))
        mutated_license = replace(self.third_party_license_text, content=b"not 0BSD\n")
        with self.assertRaisesRegex(ValueError, "material identity changed"):
            generate_l4_fixture(replace(
                self.spec, members=self.spec.members[:-2] + (
                    mutated_license, self.artifact)))


class BuildSourceLicenseClosureTests(unittest.TestCase):
    def _repository(self, directory: str) -> Path:
        root = Path(directory)
        (root / "compliance").mkdir()
        (root / "LICENSES").mkdir()
        (root / "src/third-party/vendor").mkdir(parents=True)
        (root / "src/kernel.c").parent.mkdir(exist_ok=True)
        (root / "src/kernel.c").write_text("int kernel;\n", encoding="utf-8")
        (root / "include.h").write_text("#define VALUE 1\n", encoding="utf-8")
        (root / "src/third-party/vendor/upstream.c").write_text(
            "int upstream;\n", encoding="utf-8")
        (root / "LICENSE").write_text("GPL\n", encoding="utf-8")
        (root / "LICENSES/GPL-3.0-only.txt").write_text("GPL text\n", encoding="utf-8")
        (root / "output").mkdir()
        (root / "output/generated.bin").write_bytes(b"generated")
        (root / "output/src/third-party/vendor").mkdir(parents=True)
        (root / "output/src/kernel.c.o").write_bytes(b"object")
        (root / "output/src/third-party/vendor/upstream.c.o").write_bytes(b"object")
        (root / "output/src/kernel.c.d").write_text(
            f"output/src/kernel.c.o: src/kernel.c include.h \\\n"
            f" {root}/output/generated.bin\ninclude.h:\n",
            encoding="utf-8")
        (root / "output/src/third-party/vendor/upstream.c.d").write_text(
            "output/src/third-party/vendor/upstream.c.o: "
            "src/third-party/vendor/upstream.c\n", encoding="utf-8")
        license_identity = hashlib.sha256((root / "LICENSE").read_bytes()).hexdigest()
        supporting_digest = hashlib.sha256(
            f"LICENSE\0file:{license_identity}\0".encode("ascii")).hexdigest()
        (root / "compliance/license-inventory.toml").write_text(f"""
schema = "zero.license-inventory-policy.v1"
[evidence.project]
copyright_holder = "Zero"
current_license_expression = "GPL-3.0-only"
source_identity = "project"
supporting_paths = ["LICENSE"]
supporting_digest = "{supporting_digest}"
[evidence.vendor]
copyright_holder = "Vendor"
current_license_expression = "MIT"
source_identity = "vendor@example"
supporting_paths = ["LICENSE"]
supporting_digest = "{supporting_digest}"
[[rules]]
id = "vendor"
class = "THIRD_PARTY_UPSTREAM"
evidence = "vendor"
prefixes = ["src/third-party/vendor"]
[[rules]]
id = "project"
class = "ZERO_GPL_OWNED"
evidence = "project"
fallback = true
""", encoding="utf-8")
        return root

    def test_build_closure_binds_depfiles_and_third_party_owner(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = self._repository(directory)
            (root / "output/src/kernel.c.d").write_text(
                f"output/src/kernel.c.o: src/kernel.c src/third-party/../../include.h \\\n"
                f" {root}/output/generated.bin\ninclude.h:\n",
                encoding="utf-8")
            closure = build_source_license_closure(
                root, ["src/kernel.c", "src/third-party/vendor/upstream.c"], [
                    "output/src/kernel.c.o|src/kernel.c|output/src/kernel.c.d",
                    "output/src/third-party/vendor/upstream.c.o|"
                    "src/third-party/vendor/upstream.c|"
                    "output/src/third-party/vendor/upstream.c.d",
                ])
        self.assertEqual(closure["publication"], "not-release")
        closure_members = closure["members"]
        if not isinstance(closure_members, list):
            self.fail("closure members are not a list")
        members = {item["path"]: item for item in closure_members if isinstance(item, dict)}
        self.assertEqual(members["include.h"]["license_expression"], "GPL-3.0-only")
        self.assertEqual(
            members["src/third-party/vendor/upstream.c"]["inventory_rule"], "vendor")
        self.assertEqual(
            members["src/third-party/vendor/upstream.c"]["license_expression"], "MIT")
        generated_inputs = closure["generated_inputs"]
        if not isinstance(generated_inputs, list):
            self.fail("generated inputs are not a list")
        self.assertEqual([item["path"] for item in generated_inputs], ["output/generated.bin"])

    def test_build_closure_rejects_normalized_dependency_escape(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = self._repository(directory)
            (root / "output/src/kernel.c.d").write_text(
                "output/src/kernel.c.o: src/kernel.c ../outside.h\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "dependency escapes repository"):
                build_source_license_closure(
                    root, ["src/kernel.c"],
                    ["output/src/kernel.c.o|src/kernel.c|output/src/kernel.c.d"])

    def test_build_closure_rejects_missing_and_ambiguous_inputs(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = self._repository(directory)
            with self.assertRaisesRegex(ValueError, "input is unavailable"):
                build_source_license_closure(
                    root, ["src/kernel.c", "missing.h"],
                    ["output/src/kernel.c.o|src/kernel.c|output/src/kernel.c.d"])
            (root / "output/src/kernel.c.d").unlink()
            with self.assertRaisesRegex(ValueError, "dependency file is unavailable"):
                build_source_license_closure(
                    root, ["src/kernel.c"],
                    ["output/src/kernel.c.o|src/kernel.c|output/src/kernel.c.d"])
            policy = root / "compliance/license-inventory.toml"
            policy.write_text(policy.read_text(encoding="utf-8").replace(
                "[[rules]]\nid = \"project\"",
                "[[rules]]\nid = \"duplicate\"\nclass = \"ZERO_GPL_OWNED\"\n"
                "evidence = \"project\"\nprefixes = [\"src\"]\n[[rules]]\nid = \"project\""),
                encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "multiple license owners"):
                build_source_license_closure(
                    root, ["src/third-party/vendor/upstream.c"],
                    ["output/src/third-party/vendor/upstream.c.o|"
                     "src/third-party/vendor/upstream.c|"
                     "output/src/third-party/vendor/upstream.c.d"])

    def test_build_closure_rejects_source_symlink_escape(self) -> None:
        with tempfile.TemporaryDirectory() as directory, \
                tempfile.TemporaryDirectory() as external_directory:
            root = self._repository(directory)
            external = Path(external_directory) / "external.c"
            external.write_text("int external;\n", encoding="utf-8")
            (root / "src/escape.c").symlink_to(external)
            (root / "output/src/escape.c.o").write_bytes(b"object")
            (root / "output/src/escape.c.d").write_text(
                "output/src/escape.c.o: src/escape.c\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "outside repository"):
                build_source_license_closure(
                    root, ["src/escape.c"],
                    ["output/src/escape.c.o|src/escape.c|output/src/escape.c.d"])

    def test_build_closure_rejects_mismatched_or_truncated_depfile(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = self._repository(directory)
            with self.assertRaisesRegex(ValueError, "does not match source path"):
                build_source_license_closure(
                    root, ["src/kernel.c"],
                    ["output/src/wrong.c.o|src/kernel.c|output/src/kernel.c.d"])
            (root / "output/src/kernel.c.d").write_text(
                "output/src/kernel.c.o: src/kernel.c", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "truncated"):
                build_source_license_closure(
                    root, ["src/kernel.c"],
                    ["output/src/kernel.c.o|src/kernel.c|output/src/kernel.c.d"])

    def test_build_closure_rejects_generated_input_symlink_escape(self) -> None:
        with tempfile.TemporaryDirectory() as directory, \
                tempfile.TemporaryDirectory() as external_directory:
            root = self._repository(directory)
            generated = root / "output/generated.bin"
            generated.unlink()
            external = Path(external_directory) / "generated.bin"
            external.write_bytes(b"external")
            generated.symlink_to(external)
            with self.assertRaisesRegex(ValueError, "outside repository"):
                build_source_license_closure(
                    root, ["src/kernel.c"],
                    ["output/src/kernel.c.o|src/kernel.c|output/src/kernel.c.d"])

    def test_build_closure_rejects_depfile_symlink_escape(self) -> None:
        with tempfile.TemporaryDirectory() as directory, \
                tempfile.TemporaryDirectory() as external_directory:
            root = self._repository(directory)
            depfile = root / "output/src/kernel.c.d"
            depfile.unlink()
            external = Path(external_directory) / "deps.d"
            external.write_text(
                "output/src/kernel.c.o: src/kernel.c\n", encoding="utf-8")
            depfile.symlink_to(external)
            with self.assertRaisesRegex(ValueError, "outside repository"):
                build_source_license_closure(
                    root, ["src/kernel.c"],
                    ["output/src/kernel.c.o|src/kernel.c|output/src/kernel.c.d"])

    def test_index_supporting_material_must_match_worktree(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "LICENSE").write_text("original\n", encoding="utf-8")
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            subprocess.run(["git", "-C", str(root), "add", "LICENSE"], check=True)
            _require_index_paths_match_worktree(root, ["LICENSE"])
            (root / "LICENSE").write_text("changed\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "differs from worktree"):
                _require_index_paths_match_worktree(root, ["LICENSE"])


if __name__ == "__main__":
    unittest.main()
