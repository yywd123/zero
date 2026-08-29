from __future__ import annotations

import hashlib
import io
import json
import posixpath
import subprocess
import tarfile
import tomllib
from dataclasses import dataclass
from pathlib import Path, PurePosixPath

import common


_MEMBER_KINDS = {
    "source", "third-party-source", "patch", "build-instruction",
    "license-text", "artifact", "external-binary",
}
_SOURCE_BUNDLE_KINDS = {
    "source", "third-party-source", "patch", "build-instruction", "license-text",
}
_MAX_MEMBERS = 64
_MAX_MEMBER_BYTES = 1024 * 1024
_MAX_TOTAL_BYTES = 8 * 1024 * 1024


@dataclass(frozen=True)
class FixtureMember:
    path: str
    kind: str
    content: bytes
    license_expression: str
    copyright_text: str
    provenance_owners: tuple[str, ...]
    upstream_license_expression: str | None = None
    notice: str | None = None
    local_modification: str | None = None
    patch_path: str | None = None
    source_derived: bool = False
    source_paths: tuple[str, ...] = ()
    source_reference: str | None = None
    covered_license_expressions: tuple[str, ...] = ()


@dataclass(frozen=True)
class L4FixtureSpec:
    members: tuple[FixtureMember, ...]
    build_instruction_paths: tuple[str, ...]
    license_text_paths: tuple[str, ...]
    conveyance_route: str
    source_offer: str | None = None
    installation_information_required: bool = False
    installation_information: str | None = None
    formal_distribution_release: bool = False
    expected_artifact_sources: tuple[tuple[str, tuple[str, ...]], ...] = ()
    expected_material_sha256: tuple[tuple[str, str], ...] = ()
    expected_source_references: tuple[tuple[str, str], ...] = ()


@dataclass(frozen=True)
class L4FixtureArtifacts:
    notice: bytes
    sbom: bytes
    source_bundle: bytes
    result: bytes


def _sha256(content: bytes) -> str:
    return hashlib.sha256(content).hexdigest()


def _validate_path(path: str) -> None:
    parsed = PurePosixPath(path)
    if not path or len(path.encode("utf-8")) > 256 or not path.isascii() \
            or parsed.is_absolute() or path != parsed.as_posix() \
            or any(part in {"", ".", ".."} for part in parsed.parts):
        raise ValueError(f"invalid fixture member path: {path}")


def _selected_license_is_valid(member: FixtureMember) -> bool:
    upstream = member.upstream_license_expression or member.license_expression
    branches = [branch.strip() for branch in upstream.split(" OR ")]
    return member.license_expression in branches


def _validate_spec(spec: L4FixtureSpec) -> dict[str, FixtureMember]:
    if spec.formal_distribution_release:
        raise ValueError("L4 fixture cannot claim a formal distribution release")
    if not 0 < len(spec.members) <= _MAX_MEMBERS:
        raise ValueError("L4 fixture member count is out of bounds")
    members: dict[str, FixtureMember] = {}
    total_bytes = 0
    for member in spec.members:
        _validate_path(member.path)
        if member.path in members:
            raise ValueError(f"duplicate fixture member: {member.path}")
        if member.kind not in _MEMBER_KINDS:
            raise ValueError(f"unknown fixture member kind: {member.kind}")
        if len(member.content) > _MAX_MEMBER_BYTES:
            raise ValueError(f"fixture member is too large: {member.path}")
        total_bytes += len(member.content)
        if total_bytes > _MAX_TOTAL_BYTES:
            raise ValueError("L4 fixture content budget exceeded")
        if not member.license_expression or len(member.license_expression) > 128:
            raise ValueError(f"invalid license expression: {member.path}")
        if not _selected_license_is_valid(member):
            raise ValueError(f"selected license is not an upstream branch: {member.path}")
        if len(member.provenance_owners) != 1 or not member.provenance_owners[0]:
            raise ValueError(f"fixture member must have one provenance owner: {member.path}")
        if member.kind in {"third-party-source", "external-binary"} and not member.notice:
            raise ValueError(f"third-party NOTICE is missing: {member.path}")
        if member.kind in {"third-party-source", "external-binary"}:
            if member.source_derived:
                if member.kind == "external-binary":
                    raise ValueError(f"external binary cannot be source-derived: {member.path}")
            if not member.source_reference or not member.source_reference.strip():
                raise ValueError(f"third-party source reference is missing: {member.path}")
        elif member.source_reference is not None:
            raise ValueError(f"unexpected external source reference: {member.path}")
        if member.kind != "license-text" and member.covered_license_expressions:
            raise ValueError(f"non-license member declares license coverage: {member.path}")
        if member.local_modification and member.local_modification != "none" \
                and not member.patch_path:
            raise ValueError(f"local modification patch is missing: {member.path}")
        members[member.path] = member

    expected_artifact_sources = dict(spec.expected_artifact_sources)
    if len(expected_artifact_sources) != len(spec.expected_artifact_sources):
        raise ValueError("expected artifact closure has duplicate paths")
    for member in members.values():
        if member.patch_path is not None:
            patch = members.get(member.patch_path)
            if patch is None or patch.kind != "patch":
                raise ValueError(f"local modification patch is unavailable: {member.path}")
        if member.kind == "artifact":
            if not member.source_derived or not member.source_paths:
                raise ValueError(f"built artifact lacks source closure: {member.path}")
            if not any(members.get(path) is not None and members[path].kind in {
                    "source", "third-party-source"} for path in member.source_paths):
                raise ValueError(f"built artifact source closure has no source: {member.path}")
            for source_path in member.source_paths:
                source = members.get(source_path)
                if source is None or source.kind not in _SOURCE_BUNDLE_KINDS:
                    raise ValueError(
                        f"artifact source member is unavailable: {member.path}: {source_path}")
                if source.patch_path is not None and source.patch_path not in member.source_paths:
                    raise ValueError(
                        f"artifact source closure omits local patch: {member.path}: {source.path}")
            if not any(members[path].kind == "build-instruction"
                       for path in member.source_paths):
                raise ValueError(f"artifact source closure lacks build instruction: {member.path}")
            expected_sources = expected_artifact_sources.get(member.path)
            if expected_sources is None or tuple(member.source_paths) != tuple(expected_sources):
                raise ValueError(f"artifact source closure differs from expectation: {member.path}")
        elif member.source_derived or member.source_paths:
            raise ValueError(f"non-artifact has source-derived fields: {member.path}")

    for path in spec.build_instruction_paths:
        member = members.get(path)
        if member is None or member.kind != "build-instruction":
            raise ValueError(f"build instruction is unavailable: {path}")
    for path in spec.license_text_paths:
        member = members.get(path)
        if member is None or member.kind != "license-text":
            raise ValueError(f"license text is unavailable: {path}")
    expected_materials = dict(spec.expected_material_sha256)
    material_paths = set(spec.build_instruction_paths) | set(spec.license_text_paths) | {
        member.path for member in members.values() if member.kind == "patch"
    }
    if len(expected_materials) != len(spec.expected_material_sha256) \
            or set(expected_materials) != material_paths:
        raise ValueError("controlled fixture material identity set is incomplete")
    for path, expected_sha256 in expected_materials.items():
        if not members[path].content or _sha256(members[path].content) != expected_sha256:
            raise ValueError(f"controlled fixture material identity changed: {path}")
    expected_references = dict(spec.expected_source_references)
    reference_paths = {
        member.path for member in members.values()
        if member.kind in {"third-party-source", "external-binary"}
    }
    if len(expected_references) != len(spec.expected_source_references) \
            or set(expected_references) != reference_paths \
            or any(members[path].source_reference != reference
                   for path, reference in expected_references.items()):
        raise ValueError("controlled fixture source reference identity changed")

    artifacts = [member for member in members.values() if member.kind == "artifact"]
    if set(expected_artifact_sources) != {member.path for member in artifacts}:
        raise ValueError("expected artifact closure set is incomplete")
    if artifacts and not spec.build_instruction_paths:
        raise ValueError("source-derived artifact lacks build instructions")
    referenced_paths = {path for artifact in artifacts for path in artifact.source_paths}
    required_bundle_paths = {
        member.path for member in members.values()
        if member.kind in _SOURCE_BUNDLE_KINDS - {"license-text"}
    }
    if not required_bundle_paths.issubset(referenced_paths):
        raise ValueError("artifact closure omits a source-bundle member")
    covered_licenses = {
        expression for path in spec.license_text_paths
        for expression in members[path].covered_license_expressions
    }
    required_licenses = {
        members[path].license_expression for artifact in artifacts
        for path in artifact.source_paths
        if members[path].kind in {"source", "third-party-source"}
    }
    if not required_licenses.issubset(covered_licenses):
        raise ValueError("source closure lacks a selected license text")
    gpl_artifacts = [
        artifact for artifact in artifacts
        if any(members[path].license_expression.startswith("GPL-")
               for path in artifact.source_paths)
    ]
    if gpl_artifacts:
        if "GPL-3.0-only" not in covered_licenses:
            raise ValueError("GPL source closure lacks the selected license text")
        if spec.conveyance_route == "not-applicable":
            raise ValueError("GPL artifact lacks a conveyance route")
        if spec.conveyance_route == "written-offer" \
                and (not spec.source_offer or not spec.source_offer.strip()):
            raise ValueError("GPL written-offer route lacks an offer")
        if spec.conveyance_route not in {"direct-source-bundle", "written-offer"}:
            raise ValueError("unknown GPL conveyance route")
        if spec.installation_information_required and (
                not spec.installation_information or not spec.installation_information.strip()):
            raise ValueError("required installation information is missing")
    elif spec.conveyance_route != "not-applicable":
        raise ValueError("non-GPL fixture declares a GPL conveyance route")
    return members


def _render_notice(members: dict[str, FixtureMember]) -> bytes:
    lines = ["Zero L4 compliance test fixture", "NOT A RELEASE", ""]
    for member in sorted(members.values(), key=lambda item: item.path):
        if member.notice:
            lines.extend((member.path, f"License: {member.license_expression}",
                          f"Provenance: {member.provenance_owners[0]}", member.notice, ""))
    return ("\n".join(lines).rstrip() + "\n").encode("utf-8")


def _render_sbom(members: dict[str, FixtureMember]) -> bytes:
    files = []
    relationships = []
    for index, member in enumerate(sorted(members.values(), key=lambda item: item.path), 1):
        spdx_id = f"SPDXRef-File-{index}"
        files.append({
            "SPDXID": spdx_id,
            "fileName": member.path,
            "checksums": [{"algorithm": "SHA256", "checksumValue": _sha256(member.content)}],
            "licenseConcluded": member.license_expression,
            "copyrightText": member.copyright_text,
        })
        if member.kind == "artifact":
            for source_path in member.source_paths:
                source_index = next(
                    item_index for item_index, item in enumerate(
                        sorted(members.values(), key=lambda candidate: candidate.path), 1)
                    if item.path == source_path)
                relationships.append({
                    "spdxElementId": spdx_id,
                    "relationshipType": "GENERATED_FROM",
                    "relatedSpdxElement": f"SPDXRef-File-{source_index}",
                })
    seed = hashlib.sha256("\0".join(sorted(members)).encode("utf-8")).hexdigest()
    document = {
        "spdxVersion": "SPDX-2.3",
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": "Zero-L4-test-fixture",
        "documentNamespace": f"https://zero.invalid/spdx/test-fixture/{seed}",
        "creationInfo": {"created": "1970-01-01T00:00:00Z", "creators": ["Tool: Zero-L4-fixture"]},
        "files": files,
        "relationships": relationships,
    }
    return (json.dumps(document, sort_keys=True, separators=(",", ":")) + "\n").encode()


def _render_source_bundle(members: dict[str, FixtureMember]) -> bytes:
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for member in sorted(members.values(), key=lambda item: item.path):
            if member.kind not in _SOURCE_BUNDLE_KINDS:
                continue
            info = tarfile.TarInfo(member.path)
            info.size = len(member.content)
            info.mode = 0o644
            info.mtime = 0
            info.uid = 0
            info.gid = 0
            info.uname = ""
            info.gname = ""
            archive.addfile(info, io.BytesIO(member.content))
    return output.getvalue()


def generate_l4_fixture(spec: L4FixtureSpec) -> L4FixtureArtifacts:
    members = _validate_spec(spec)
    notice = _render_notice(members)
    sbom = _render_sbom(members)
    source_bundle = _render_source_bundle(members)
    result = {
        "scope": "repository-license-migration-l4-fixture",
        "publication": "not-release",
        "formal_distribution_release": False,
        "distribution_release_manifest": None,
        "system_artifact_set": None,
        "member_count": len(members),
        "member_compliance": [{
            "path": member.path,
            "kind": member.kind,
            "license_expression": member.license_expression,
            "content_sha256": _sha256(member.content),
            "provenance_owner": member.provenance_owners[0],
            "source_reference": member.source_reference,
        } for member in sorted(members.values(), key=lambda item: item.path)],
        "conveyance_route": spec.conveyance_route,
        "installation_information_required": spec.installation_information_required,
        "source_offer_sha256": _sha256(spec.source_offer.encode("utf-8"))
        if spec.source_offer is not None else None,
        "installation_information_sha256": _sha256(
            spec.installation_information.encode("utf-8"))
        if spec.installation_information is not None else None,
        "notice_sha256": _sha256(notice),
        "sbom_sha256": _sha256(sbom),
        "source_bundle_sha256": _sha256(source_bundle),
    }
    return L4FixtureArtifacts(
        notice=notice,
        sbom=sbom,
        source_bundle=source_bundle,
        result=(json.dumps(result, sort_keys=True, separators=(",", ":")) + "\n").encode(),
    )


def verify_l4_fixture(spec: L4FixtureSpec, artifacts: L4FixtureArtifacts) -> list[str]:
    expected = generate_l4_fixture(spec)
    violations = []
    for name in ("notice", "sbom", "source_bundle", "result"):
        if getattr(artifacts, name) != getattr(expected, name):
            violations.append(f"L4 fixture {name} differs from the canonical projection")
    return violations


def _dependency_inputs(path: Path) -> tuple[str, list[str]]:
    text = path.read_text(encoding="utf-8")
    if not text.endswith("\n") or text.endswith("\\\n"):
        raise ValueError(f"truncated build dependency file: {path}")
    logical = text.replace("\\\n", " ")
    lines = logical.splitlines()
    first_rule = lines[0] if lines else ""
    target, separator, dependencies = first_rule.partition(":")
    parsed_dependencies = dependencies.split()
    if not separator or not target:
        raise ValueError(f"malformed build dependency file: {path}")
    for rule in lines[1:]:
        if not rule.strip():
            continue
        phony_target, phony_separator, phony_dependencies = rule.partition(":")
        if not phony_target or not phony_separator or phony_dependencies.strip():
            raise ValueError(f"malformed build dependency file tail: {path}")
    return target, parsed_dependencies


def _normalized_dependency_path(root: Path, dependency: str) -> str:
    normalized = PurePosixPath(posixpath.normpath(dependency))
    if normalized.is_absolute():
        try:
            normalized = normalized.relative_to(PurePosixPath(root.resolve().as_posix()))
        except ValueError as error:
            raise ValueError(
                f"build dependency escapes repository: {dependency}") from error
    if any(part == ".." for part in normalized.parts):
        raise ValueError(f"build dependency escapes repository: {dependency}")
    return normalized.as_posix()


def _validated_regular_file(root: Path, relative: str, label: str) -> Path:
    parsed = Path(relative)
    if parsed.is_absolute() or ".." in parsed.parts or parsed.as_posix() != relative:
        raise ValueError(f"{label} path escapes repository: {relative}")
    absolute = root / parsed
    if not absolute.is_file():
        raise ValueError(f"{label} is unavailable: {relative}")
    resolved_root = root.resolve()
    try:
        absolute.resolve(strict=True).relative_to(resolved_root)
    except (OSError, ValueError) as error:
        raise ValueError(f"{label} resolves outside repository: {relative}") from error
    if any(root.joinpath(*parsed.parts[:depth]).is_symlink()
           for depth in range(1, len(parsed.parts) + 1)):
        raise ValueError(f"{label} path contains a symlink: {relative}")
    return absolute


def _closure_file_identity(root: Path, path: Path) -> dict[str, object]:
    return {
        "path": path.relative_to(root).as_posix(),
        "bytes": path.stat().st_size,
        "sha256": common.sha256_file(path),
    }


def _index_supporting_digest(root: Path, paths: list[str]) -> str:
    staged = subprocess.run(
        ["git", "--no-replace-objects", "ls-files", "--stage", "-z"], cwd=root,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if staged.returncode != 0:
        raise ValueError("could not read staged supporting material identities")
    entries: dict[str, tuple[str, str]] = {}
    for record in (item for item in staged.stdout.split(b"\0") if item):
        metadata, separator, raw_path = record.partition(b"\t")
        fields = metadata.split()
        if not separator or len(fields) != 3 or fields[2] != b"0":
            raise ValueError("staged supporting material inventory is not stage-0")
        entries[raw_path.decode("utf-8")] = (
            fields[0].decode("ascii"), fields[1].decode("ascii"))
    gitlinks = {path: oid for path, (mode, oid) in entries.items() if mode == "160000"}
    digest = hashlib.sha256()
    for path in sorted(paths):
        digest.update(path.encode("utf-8"))
        digest.update(b"\0")
        entry = entries.get(path)
        if entry is not None and entry[0] != "160000":
            identity = f"index:{entry[0]}:{entry[1]}"
        else:
            owners = [owner for owner in gitlinks if path.startswith(owner + "/")]
            if len(owners) != 1:
                raise ValueError(f"supporting material is outside staged inventory: {path}")
            owner = owners[0]
            member = subprocess.run(
                ["git", "--no-replace-objects", "-C", str(root / owner), "show",
                 f"{gitlinks[owner]}:{path[len(owner) + 1:]}"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
            if member.returncode != 0:
                raise ValueError(f"gitlink supporting material is unavailable: {path}")
            identity = (f"gitlink-member:{gitlinks[owner]}:"
                        f"{hashlib.sha256(member.stdout).hexdigest()}")
        digest.update(identity.encode("ascii"))
        digest.update(b"\0")
    return digest.hexdigest()


def _worktree_supporting_digest(root: Path, paths: list[str]) -> str:
    digest = hashlib.sha256()
    for path in sorted(paths):
        absolute = _validated_regular_file(root, path, "license supporting material")
        digest.update(path.encode("utf-8"))
        digest.update(b"\0")
        digest.update(f"file:{common.sha256_file(absolute)}".encode("ascii"))
        digest.update(b"\0")
    return digest.hexdigest()


def _require_index_paths_match_worktree(root: Path, paths: list[str]) -> None:
    result = subprocess.run(
        ["git", "--no-replace-objects", "diff", "--quiet", "--", *paths], cwd=root,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if result.returncode == 1:
        raise ValueError("license index supporting material differs from worktree")
    if result.returncode != 0:
        raise ValueError("could not compare license supporting material to index")


def build_source_license_closure(
        root: Path, direct_inputs: list[str], dependency_records: list[str]) -> dict[str, object]:
    policy_path = _validated_regular_file(
        root, "compliance/license-inventory.toml", "license inventory")
    try:
        policy = tomllib.loads(policy_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, tomllib.TOMLDecodeError) as error:
        raise ValueError(f"license inventory is unavailable: {error}") from error
    rules = policy.get("rules")
    evidence = policy.get("evidence")
    if not isinstance(rules, list) or not isinstance(evidence, dict):
        raise ValueError("license inventory lacks rules or evidence")
    index_snapshot = policy.get("snapshot_semantics") in {
        "index-anchor", "index-cutover", "index-post-cutover"}
    if index_snapshot:
        _require_index_paths_match_worktree(root, ["compliance/license-inventory.toml"])

    if not direct_inputs or not dependency_records:
        raise ValueError("build source or dependency record set is empty")
    source_paths = set(direct_inputs)
    generated_inputs: set[str] = set()
    dependency_identities: list[dict[str, object]] = []
    seen_objects: set[str] = set()
    seen_depfiles: set[str] = set()
    dependency_sources: set[str] = set()
    for record in dependency_records:
        fields = record.split("|")
        if len(fields) != 3 or not all(fields):
            raise ValueError(f"malformed build dependency record: {record}")
        object_path, primary_source, dependency_file = fields
        if any(path.is_absolute() or ".." in path.parts or path.as_posix() != value
               for path, value in ((Path(object_path), object_path),
                                   (Path(primary_source), primary_source))):
            raise ValueError(f"build dependency record has a noncanonical path: {record}")
        if object_path in seen_objects or dependency_file in seen_depfiles:
            raise ValueError(f"duplicate build dependency record: {record}")
        seen_objects.add(object_path)
        seen_depfiles.add(dependency_file)
        dependency_sources.add(primary_source)
        if primary_source not in source_paths:
            raise ValueError(f"dependency source is absent from direct inputs: {primary_source}")
        object_suffix = f"/{primary_source}.o"
        if not object_path.endswith(object_suffix):
            raise ValueError(f"build object does not match source path: {record}")
        object_root = object_path[:-len(object_suffix)]
        expected_depfile = (f"{object_root}/{primary_source}.o.d"
                            if Path(primary_source).suffix == ".S"
                            else f"{object_root}/{primary_source}.d")
        if dependency_file != expected_depfile:
            raise ValueError(f"build depfile does not match source path: {record}")
        _validated_regular_file(root, object_path, "build object")
        absolute = _validated_regular_file(
            root, dependency_file, "build dependency file")
        target, dependencies = _dependency_inputs(absolute)
        if target != object_path or primary_source not in dependencies:
            raise ValueError(f"build dependency record does not match depfile: {record}")
        dependency_identities.append({
            "object": object_path,
            "source": primary_source,
            "depfile": _closure_file_identity(root, absolute),
        })
        for dependency in dependencies:
            dependency_path = Path(_normalized_dependency_path(root, dependency))
            if dependency_path.is_relative_to(Path("output")):
                generated_inputs.add(dependency_path.as_posix())
                continue
            source_paths.add(dependency_path.as_posix())
    compiled_sources = {
        path for path in source_paths if Path(path).suffix in {".c", ".S"}
    }
    if dependency_sources != compiled_sources:
        raise ValueError("build dependency records do not cover compiled sources")
    source_paths.update({"LICENSE", "LICENSES/GPL-3.0-only.txt"})

    fallback_rules = [rule for rule in rules if isinstance(rule, dict) and rule.get("fallback") is True]
    if len(fallback_rules) != 1:
        raise ValueError("license inventory lacks one fallback rule")
    fallback = fallback_rules[0]
    members: list[dict[str, object]] = []
    gitlink_identities: dict[str, str] = {}
    selected_evidence: dict[str, dict[str, object]] = {}
    for source_path in sorted(source_paths):
        parsed = Path(source_path)
        if parsed.is_absolute() or ".." in parsed.parts:
            raise ValueError(f"build source path escapes repository: {source_path}")
        absolute = _validated_regular_file(root, source_path, "build source input")
        normalized = parsed.as_posix()
        owners = []
        third_party_root: str | None = None
        for rule in rules:
            if not isinstance(rule, dict) or rule.get("fallback") is True:
                continue
            exact = rule.get("paths", [])
            prefixes = rule.get("prefixes", [])
            if normalized in exact or any(
                    normalized == prefix or normalized.startswith(str(prefix) + "/")
                    for prefix in prefixes):
                owners.append(rule)
                continue
            if rule.get("class") == "THIRD_PARTY_UPSTREAM" and any(
                    normalized.startswith(str(owner) + "/") and (root / str(owner)).is_dir()
                    for owner in exact):
                owners.append(rule)
                third_party_root = next(
                    str(owner) for owner in exact if normalized.startswith(str(owner) + "/"))
        if len(owners) > 1:
            raise ValueError(f"build source has multiple license owners: {normalized}")
        owner = owners[0] if owners else fallback
        evidence_record = evidence.get(owner.get("evidence"))
        if not isinstance(evidence_record, dict):
            raise ValueError(f"build source license evidence is unavailable: {normalized}")
        evidence_id = owner.get("evidence")
        supporting_paths = evidence_record.get("supporting_paths")
        if not isinstance(evidence_id, str) or not all(
                isinstance(evidence_record.get(key), str) and evidence_record[key]
                for key in ("copyright_holder", "current_license_expression",
                            "source_identity", "supporting_digest")) \
                or not isinstance(supporting_paths, list) or not supporting_paths \
                or not all(isinstance(path, str) and path for path in supporting_paths):
            raise ValueError(f"build source license evidence is incomplete: {normalized}")
        if evidence_id not in selected_evidence:
            expected_supporting_digest = evidence_record["supporting_digest"]
            if len(expected_supporting_digest) != 64 or any(
                    character not in "0123456789abcdef"
                    for character in expected_supporting_digest):
                raise ValueError(f"license supporting digest is invalid: {normalized}")
            if index_snapshot:
                _require_index_paths_match_worktree(root, supporting_paths)
            actual_supporting_digest = (_index_supporting_digest(root, supporting_paths)
                                        if index_snapshot else
                                        _worktree_supporting_digest(root, supporting_paths))
            if actual_supporting_digest != expected_supporting_digest:
                raise ValueError(f"license supporting material changed: {normalized}")
            selected_evidence[evidence_id] = {
                "evidence_id": evidence_id,
                "copyright_holder": evidence_record["copyright_holder"],
                "license_expression": evidence_record["current_license_expression"],
                "source_identity": evidence_record["source_identity"],
                "inventory_supporting_digest": evidence_record["supporting_digest"],
                "supporting_materials": [
                    _closure_file_identity(
                        root, _validated_regular_file(
                            root, path, "license supporting material"))
                    for path in supporting_paths
                ],
            }
        member = {
            **_closure_file_identity(root, absolute),
            "inventory_rule": owner.get("id"),
            "classification": owner.get("class"),
            "license_expression": evidence_record.get("current_license_expression"),
        }
        if third_party_root is not None:
            if third_party_root not in gitlink_identities:
                staged = subprocess.run(
                    ["git", "--no-replace-objects", "ls-files", "--stage", "--",
                     third_party_root], cwd=root,
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
                fields = staged.stdout.split()
                if staged.returncode != 0 or len(fields) != 4 or fields[0] != "160000" \
                        or fields[2] != "0" or fields[3] != third_party_root:
                    raise ValueError(f"third-party source root is not a gitlink: {third_party_root}")
                gitlink_oid = fields[1]
                commit = subprocess.run(
                    ["git", "--no-replace-objects", "-C", str(root / third_party_root),
                     "cat-file", "-e", f"{gitlink_oid}^{{commit}}"],
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
                checkout = subprocess.run(
                    ["git", "--no-replace-objects", "-C", str(root / third_party_root),
                     "rev-parse", "HEAD"],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
                dirty = subprocess.run(
                    ["git", "--no-replace-objects", "-C", str(root / third_party_root),
                     "status", "--porcelain"],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
                if commit.returncode != 0 or checkout.returncode != 0 \
                        or checkout.stdout.strip() != gitlink_oid \
                        or dirty.returncode != 0 or dirty.stdout:
                    raise ValueError(f"third-party gitlink checkout changed: {third_party_root}")
                gitlink_identities[third_party_root] = gitlink_oid
            member["source_root"] = {
                "path": third_party_root,
                "gitlink_oid": gitlink_identities[third_party_root],
            }
            member_path = normalized[len(third_party_root) + 1:]
            tree_entry = subprocess.run(
                ["git", "--no-replace-objects", "-C", str(root / third_party_root),
                 "ls-tree", gitlink_identities[third_party_root], "--", member_path],
                text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
            entry_fields = tree_entry.stdout.partition("\t")[0].split()
            if tree_entry.returncode != 0 or len(entry_fields) != 3 \
                    or entry_fields[0] not in {"100644", "100755"} \
                    or entry_fields[1] != "blob":
                raise ValueError(f"third-party member is absent from gitlink: {normalized}")
            blob = subprocess.run(
                ["git", "--no-replace-objects", "-C", str(root / third_party_root),
                 "cat-file", "blob", entry_fields[2]], stdout=subprocess.PIPE,
                stderr=subprocess.PIPE, check=False)
            if blob.returncode != 0 or hashlib.sha256(blob.stdout).hexdigest() != member["sha256"]:
                raise ValueError(f"third-party member differs from gitlink: {normalized}")
        members.append(member)
    generated = []
    for generated_path in sorted(generated_inputs):
        absolute = _validated_regular_file(
            root, generated_path, "generated build input")
        generated.append(_closure_file_identity(root, absolute))
    payload: dict[str, object] = {
        "schema": "zero.build-source-license-closure.v1",
        "scope": "build-input-license-diagnostic",
        "publication": "not-release",
        "artifact_provenance_claim": False,
        "inventory": _closure_file_identity(root, policy_path),
        "members": members,
        "generated_inputs": generated,
        "dependency_records": dependency_identities,
        "owner_evidence": [selected_evidence[key] for key in sorted(selected_evidence)],
    }
    return {**payload, "identity": common.value_identity(payload)}
