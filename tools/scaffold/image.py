from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
from pathlib import Path, PurePosixPath

import common


class ImageError(RuntimeError):
    pass


def verify_image_result(result_path: Path, source_efi: Path | None = None) -> dict[str, object]:
    try:
        result = json.loads(result_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ImageError(f"could not read ImageResult: {error}") from error
    if not isinstance(result, dict) or result.get("schema") != "scaffold.image-result.v1":
        raise ImageError("unsupported ImageResult schema")
    spec = result.get("spec")
    artifact = result.get("artifact")
    if not isinstance(spec, dict) or not isinstance(artifact, dict):
        raise ImageError("ImageResult lacks spec or artifact")
    if common.value_identity(spec) != result.get("spec_identity"):
        raise ImageError("ImageSpec identity mismatch")
    identity_input = dict(result)
    identity_input.pop("identity", None)
    if common.value_identity(identity_input) != result.get("identity"):
        raise ImageError("ImageResult identity mismatch")
    image_path = artifact.get("path")
    if not isinstance(image_path, str):
        raise ImageError("ImageResult artifact path is invalid")
    image = Path(image_path)
    if not image.is_file() or image.stat().st_size != artifact.get("bytes") \
            or common.sha256_file(image) != artifact.get("sha256"):
        raise ImageError("ImageResult artifact identity mismatch")
    if source_efi is not None:
        members = spec.get("members")
        if not isinstance(members, list):
            raise ImageError("ImageSpec members are invalid")
        for member in members:
            if not isinstance(member, dict) or not isinstance(member.get("image_path"), str):
                raise ImageError("ImageSpec member is invalid")
            member_path = PurePosixPath(member["image_path"])
            source = source_efi.joinpath(*member_path.parts[1:])
            if not source.is_file() or source.stat().st_size != member.get("bytes") \
                    or common.sha256_file(source) != member.get("sha256"):
                raise ImageError(f"ImageResult source member mismatch: {member['image_path']}")
    return result


def build_fat32_esp(
    source_efi: Path,
    output: Path,
    result_path: Path,
    members: list[tuple[str, str]],
    *,
    capacity_bytes: int = 64 * 1024 * 1024,
    label: str = "ZEROESP",
    bindings: dict[str, object] | None = None,
) -> dict[str, object]:
    if capacity_bytes <= 0:
        raise ImageError("image capacity must be positive")
    if not source_efi.is_dir():
        raise ImageError(f"EFI source directory is missing: {source_efi}")
    normalized = _normalize_members(source_efi, members)
    spec = {
        "schema": "scaffold.image-spec.v1",
        "kind": "fat32-esp",
        "purpose": "test-boot-media",
        "publication": "not-release",
        "reproducible": False,
        "capacity_bytes": capacity_bytes,
        "label": label,
        "members": normalized,
        "bindings": bindings or {},
    }
    spec_identity = common.value_identity(spec)
    temporary = output.with_name(f".{output.name}.{os.getpid()}.tmp")
    verify_dir = output.with_name(f".{output.name}.{os.getpid()}.verify")
    output.parent.mkdir(parents=True, exist_ok=True)
    try:
        with temporary.open("wb") as stream:
            stream.truncate(capacity_bytes)
        _run(["mkfs.vfat", "-F", "32", "-n", label, str(temporary)])
        _run(["mcopy", "-s", "-i", str(temporary), str(source_efi), "::/"])
        verify_dir.mkdir()
        for member in normalized:
            extracted = verify_dir / str(member["image_path"]).replace("/", "_")
            _run(["mcopy", "-i", str(temporary), f"::/{member['image_path']}", str(extracted)])
            if common.sha256_file(extracted) != member["sha256"]:
                raise ImageError(f"image member identity mismatch: {member['image_path']}")
            member_path = PurePosixPath(str(member["image_path"]))
            source = source_efi.joinpath(*member_path.parts[1:])
            if common.sha256_file(source) != member["sha256"]:
                raise ImageError(f"source member changed during image construction: {source}")
        temporary.chmod(0o444)
        temporary.replace(output)
    finally:
        temporary.unlink(missing_ok=True)
        shutil.rmtree(verify_dir, ignore_errors=True)

    artifact = {
        "role": "test-boot-media",
        "path": str(output),
        "bytes": output.stat().st_size,
        "sha256": common.sha256_file(output),
    }
    result: dict[str, object] = {
        "schema": "scaffold.image-result.v1",
        "spec_identity": spec_identity,
        "spec": spec,
        "artifact": artifact,
    }
    result["identity"] = common.value_identity(result)
    common.write_json(result_path, result)
    return result


def _normalize_members(source_efi: Path, members: list[tuple[str, str]]) -> list[dict[str, object]]:
    if not members:
        raise ImageError("at least one image member is required")
    normalized: list[dict[str, object]] = []
    roles: set[str] = set()
    paths: set[str] = set()
    for role, raw_path in members:
        image_path = PurePosixPath(raw_path)
        if not role or role in roles:
            raise ImageError(f"duplicate or empty image member_role: {role}")
        if image_path.is_absolute() or ".." in image_path.parts \
                or not image_path.parts or image_path.parts[0].lower() != "efi":
            raise ImageError(f"invalid EFI image member path: {raw_path}")
        path_text = str(PurePosixPath("EFI", *image_path.parts[1:]))
        if path_text in paths:
            raise ImageError(f"duplicate image member path: {path_text}")
        source = source_efi.joinpath(*image_path.parts[1:])
        if not source.is_file():
            raise ImageError(f"image member is missing: {source}")
        normalized.append({
            "member_role": role,
            "image_path": path_text,
            "bytes": source.stat().st_size,
            "sha256": common.sha256_file(source),
        })
        roles.add(role)
        paths.add(path_text)
    return sorted(normalized, key=lambda member: str(member["member_role"]))


def _run(command: list[str]) -> None:
    try:
        result = common.run_command(command, output_mode="quiet", execution_timeout=30)
    except OSError as error:
        raise ImageError(f"could not launch {command[0]}: {error}") from error
    if result.exit_code != 0 or result.timed_out:
        raise ImageError(f"image tool failed: {common.shell_command(command)}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="command", required=True)
    build_parser = commands.add_parser("build")
    build_parser.add_argument("--source-efi", type=Path, required=True)
    build_parser.add_argument("--output", type=Path, required=True)
    build_parser.add_argument("--result", type=Path, required=True)
    build_parser.add_argument("--member", action="append", required=True, metavar="ROLE=EFI/PATH")
    verify_parser = commands.add_parser("verify")
    verify_parser.add_argument("--result", type=Path, required=True)
    verify_parser.add_argument("--source-efi", type=Path)
    arguments = parser.parse_args(argv)
    if arguments.command == "verify":
        try:
            result = verify_image_result(arguments.result, arguments.source_efi)
        except ImageError as error:
            print(f"image: {error}", file=sys.stderr)
            return 1
        print(result["artifact"]["sha256"], result["spec_identity"], result["identity"], result["artifact"]["path"])
        return 0
    members: list[tuple[str, str]] = []
    for value in arguments.member:
        role, separator, path = value.partition("=")
        if not separator:
            parser.error("--member must use ROLE=EFI/PATH")
        members.append((role, path))
    try:
        result = build_fat32_esp(
            arguments.source_efi,
            arguments.output,
            arguments.result,
            members,
        )
    except ImageError as error:
        print(f"image: {error}", file=sys.stderr)
        return 1
    print(result["artifact"]["sha256"], result["spec_identity"], result["identity"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
