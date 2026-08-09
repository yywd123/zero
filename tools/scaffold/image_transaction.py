from __future__ import annotations

import argparse
import json
import shutil
from pathlib import Path

import build
import common
import config
import image as image_builder


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("image", help="construct a persistent boot media artifact")
    parser.add_argument("profile", nargs="?", default="qemu-integration")
    parser.add_argument("-P", "--build-policy", choices=("ensure", "reuse", "never"), default="ensure")
    parser.add_argument("-f", "--force", action="store_true", help="rebuild the image for the same input identity")
    parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def run(arguments: argparse.Namespace) -> int:
    try:
        result = create(arguments.profile, arguments.build_policy, arguments.output, arguments.force)
    except (config.ConfigError, image_builder.ImageError, OSError, ValueError) as error:
        print(f"image: {error}")
        return 1
    print(f"image {arguments.profile}: PASS")
    print(f"artifact: {result['artifact']['path']}")
    print(f"result: {result['_result_path']}")
    return 0


def create(profile_name: str, build_policy: str, output_mode: str, force: bool = False) -> dict[str, object]:
    profile = config.image_profile(profile_name)
    debug_profile = config.debug_profile(str(profile["debug"]))
    run_spec = debug_profile.get("run")
    if not isinstance(run_spec, dict):
        raise ValueError("image profile requires a Debug RunSpec")
    build_name = str(profile["build"])
    compiler = str(debug_profile["compiler"])
    build_mode = str(debug_profile["build_mode"])
    build_identity = build.identity_for(build_name, compiler, build_mode)
    build_result_path = common.REPO_ROOT / "output/scaffold-results/build" / f"{build_identity}.json"
    reusable = build_result_path.is_file() and _build_result_is_reusable(build_result_path, build_name, build_identity)
    if build_policy == "reuse" and not reusable:
        raise ValueError(f"no reusable BuildResult for {build_name}")
    if build_policy == "ensure" and not reusable:
        status = build.run(argparse.Namespace(
            profile=build_name, cc=compiler, mode=build_mode, f=False, output=output_mode,
        ))
        if status != 0:
            raise ValueError(f"BuildResult failed for {build_name}")
    if not build_result_path.is_file():
        raise ValueError(f"BuildResult is required for {build_name}")
    build_result = _read_json(build_result_path)

    transaction_identity = common.value_identity({
        "schema": "scaffold.image-transaction.v1",
        "profile": profile_name,
        "profile_identity": config.profile_identity("image", profile_name),
        "build_identity": build_identity,
        "run_spec_identity": common.value_identity(run_spec),
    })
    image_dir = common.REPO_ROOT / "output/scaffold-images" / transaction_identity
    result_path = common.REPO_ROOT / "output/scaffold-results/image" / f"{transaction_identity}.json"
    if not force and _image_result_is_reusable(result_path, transaction_identity):
        result = _read_json(result_path)
        result["_result_path"] = str(result_path.relative_to(common.REPO_ROOT))
        return result
    image_dir.mkdir(parents=True, exist_ok=True)
    result_path.parent.mkdir(parents=True, exist_ok=True)
    source_root = image_dir / "source"
    if source_root.exists():
        shutil.rmtree(source_root)
    source_efi = source_root / "EFI"
    source_efi.mkdir(parents=True)

    member_specs = profile["members"]
    assert isinstance(member_specs, list)
    members: list[tuple[str, str]] = []
    for member in member_specs:
        assert isinstance(member, dict)
        destination = source_root / str(member["image_path"])
        destination.parent.mkdir(parents=True, exist_ok=True)
        source_role = member.get("source_role")
        if isinstance(source_role, str):
            source = _artifact_path(build_result, source_role)
            if source is None:
                raise ValueError(f"BuildResult lacks image member role: {source_role}")
            shutil.copyfile(source, destination)
        elif member.get("generated") == "integration-manifest":
            payload = _artifact_path(build_result, "runtime-payload")
            if payload is None:
                raise ValueError("BuildResult lacks runtime-payload")
            prepare = common.run_command([
                "python3", "scripts/write-integration-test-manifest.py",
                str(destination), str(payload), str(run_spec["iterations"]),
                str(run_spec["seed"]), str(run_spec["inject_mask"]), str(run_spec["profile"]),
            ], output_mode=output_mode, log_path=image_dir / "prepare.log", execution_timeout=120)
            if prepare.exit_code != 0:
                raise ValueError("integration manifest generation failed")
        else:
            raise ValueError(f"unsupported generated image member: {member.get('generated')}")
        members.append((str(member["role"]), str(member["image_path"])))

    result = image_builder.build_fat32_esp(
        source_efi,
        image_dir / "esp.img",
        result_path,
        members,
        size_bytes=int(profile["size_bytes"]),
        label=str(profile["label"]),
        bindings={
            "image_profile": profile_name,
            "image_profile_identity": config.profile_identity("image", profile_name),
            "build_identity": build_identity,
            "run_spec_identity": common.value_identity(run_spec),
        },
    )
    shutil.rmtree(source_root)
    result["_result_path"] = str(result_path.relative_to(common.REPO_ROOT))
    return result


def _read_json(path: Path) -> dict[str, object]:
    value = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(value, dict):
        raise ValueError("result must be a JSON object")
    return value


def _artifact_path(result: dict[str, object], role: str) -> Path | None:
    artifacts = result.get("artifacts")
    if not isinstance(artifacts, list):
        return None
    for artifact in artifacts:
        if isinstance(artifact, dict) and artifact.get("role") == role and isinstance(artifact.get("path"), str):
            return common.REPO_ROOT / artifact["path"]
    return None


def _build_result_is_reusable(path: Path, profile: str, identity: str) -> bool:
    try:
        result = _read_json(path)
        if result.get("status") != "PASS" or result.get("profile") != profile or result.get("build_identity") != identity:
            return False
        artifacts = result.get("artifacts")
        return isinstance(artifacts, list) and bool(artifacts) and all(
            isinstance(item, dict)
            and isinstance(item.get("path"), str)
            and (common.REPO_ROOT / item["path"]).is_file()
            and common.sha256_file(common.REPO_ROOT / item["path"]) == item.get("sha256")
            for item in artifacts
        )
    except (OSError, ValueError, TypeError):
        return False


def _image_result_is_reusable(path: Path, transaction_identity: str) -> bool:
    try:
        result = _read_json(path)
        spec = result.get("spec")
        artifact = result.get("artifact")
        if result.get("schema") != "scaffold.image-result.v1" or not isinstance(spec, dict) or not isinstance(artifact, dict):
            return False
        bindings = spec.get("bindings")
        image_path = artifact.get("path")
        if not isinstance(bindings, dict) or not isinstance(image_path, str):
            return False
        if common.value_identity({
            "schema": "scaffold.image-transaction.v1",
            "profile": bindings.get("image_profile"),
            "profile_identity": bindings.get("image_profile_identity"),
            "build_identity": bindings.get("build_identity"),
            "run_spec_identity": bindings.get("run_spec_identity"),
        }) != transaction_identity:
            return False
        image = Path(image_path)
        return image.is_file() and image.stat().st_size == artifact.get("bytes") \
            and common.sha256_file(image) == artifact.get("sha256")
    except (OSError, ValueError, TypeError):
        return False
