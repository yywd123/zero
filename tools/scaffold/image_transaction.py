from __future__ import annotations

import argparse
import json
import shutil
import secrets
from pathlib import Path

import build
import build_output
import common
import config
import image as image_builder
import integration_manifest


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("image", help="construct a persistent boot media artifact")
    parser.add_argument("profile", nargs="?", default="qemu-integration")
    parser.add_argument("-P", "--build-policy", choices=("ensure", "reuse", "never"), default="ensure")
    parser.add_argument("-f", "--force", action="store_true", help="rebuild the image for the same input identity")
    parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def run(arguments: argparse.Namespace) -> int:
    try:
        result = create(arguments.profile, arguments.build_policy, arguments.output, arguments.force)
    except (config.ConfigError, image_builder.ImageError, build_output.BuildOutputError,
            OSError, ValueError) as error:
        print(f"image: {error}")
        return 1
    print(f"image {arguments.profile}: PASS")
    print(f"artifact: {result['artifact']['path']}")
    print(f"result: {result['_result_path']}")
    return 0


def create(profile_name: str, build_policy: str, output_mode: str, force: bool = False) -> dict[str, object]:
    profile = config.image_profile(profile_name)
    debug_profile = config.debug_profile(str(profile["debug_profile"]))
    run_spec = debug_profile.get("run")
    if not isinstance(run_spec, dict):
        raise ValueError("image profile requires a Debug RunSpec")
    run_spec = dict(run_spec)
    if run_spec.get("seed") is None:
        run_spec["seed"] = secrets.randbelow(0x100000000)
    build_name = str(profile["build"])
    compiler = str(debug_profile["compiler"])
    build_mode = str(debug_profile["build_mode"])
    build_identity = build.identity_for(build_name, compiler, build_mode)
    build_namespace = build.namespace_for(build_name, compiler, build_mode)
    build_result_path = common.REPO_ROOT / "output/scaffold-results/build" / build_identity / "result.json"
    transaction_identity = common.value_identity({
        "schema": "scaffold.image-transaction.v2",
        "profile": profile_name,
        "profile_identity": config.profile_identity("image", profile_name),
        "build_identity": build_identity,
        "run_spec_identity": common.value_identity(run_spec),
    })
    try:
        reusable = build_result_path.is_file() and _build_result_is_reusable(
            build_result_path, build_name, build_identity, build_namespace,
        )
    except build_output.BuildOutputError as error:
        if build_policy != "ensure":
            _write_build_output_error(
                transaction_identity, profile_name, error,
            )
            raise
        reusable = False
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

    try:
        with build_output.named_exclusive_lock("image", transaction_identity):
            return _create_locked(
                profile_name, profile, run_spec, build_name, build_identity,
                build_namespace, build_result_path, transaction_identity, force,
            )
    except build_output.BuildOutputError as error:
        _write_build_output_error(transaction_identity, profile_name, error)
        raise


def _write_build_output_error(
    transaction_identity: str,
    profile_name: str,
    error: build_output.BuildOutputError,
) -> None:
    result_path = (
        common.REPO_ROOT / "output/scaffold-results/image"
        / f"{transaction_identity}.json"
    )
    result_path.parent.mkdir(parents=True, exist_ok=True)
    terminal = {
        "schema": "scaffold.image-transaction-result.v1",
        "transaction_identity": transaction_identity,
        "profile": profile_name,
        "status": "ERROR",
        "reason": "BUILD_OUTPUT_UNAVAILABLE",
        "error": str(error),
    }
    terminal["identity"] = common.value_identity(terminal)
    common.write_json(result_path, terminal)


def _create_locked(
    profile_name: str,
    profile: dict[str, object],
    run_spec: dict[str, object],
    build_name: str,
    build_identity: str,
    build_namespace: build_output.BuildOutputNamespace,
    build_result_path: Path,
    transaction_identity: str,
    force: bool,
) -> dict[str, object]:
    image_dir = common.REPO_ROOT / "output/scaffold-images" / transaction_identity
    result_path = common.REPO_ROOT / "output/scaffold-results/image" / f"{transaction_identity}.json"
    if not force and _image_result_is_reusable(result_path, transaction_identity):
        result = _read_json(result_path)
        result["_result_path"] = str(result_path.relative_to(common.REPO_ROOT))
        return result
    image_dir.mkdir(parents=True, exist_ok=True)
    result_path.parent.mkdir(parents=True, exist_ok=True)
    nonce = secrets.token_hex(16)
    source_root = image_dir / f".source.{nonce}"
    build_result = build_output.snapshot_build_result(
        build_namespace,
        build_result_path,
        profile=build_name,
        build_identity=build_identity,
        required_roles=("efi", "runtime-payload"),
        snapshot_root=image_dir / f".build-inputs.{nonce}",
    )
    source_efi = source_root / "EFI"
    source_efi.mkdir(parents=True, exist_ok=False)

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
                raise ValueError(f"BuildResult lacks artifact role for image member: {source_role}")
            shutil.copyfile(source, destination)
        elif member.get("generator") == "integration-manifest":
            payload = _artifact_path(build_result, "runtime-payload")
            if payload is None:
                raise ValueError("BuildResult lacks runtime-payload")
            integration_manifest.write(
                destination, payload, int(run_spec["iterations"]), int(run_spec["seed"]),
                tuple(run_spec["inject"]), str(run_spec["test_profile"]), "exit",
            )
        else:
            raise ValueError(f"unsupported image member generator: {member.get('generator')}")
        members.append((str(member["member_role"]), str(member["image_path"])))

    try:
        result = image_builder.build_fat32_esp(
            source_efi,
            image_dir / "esp.img",
            result_path,
            members,
            capacity_bytes=int(profile["capacity_bytes"]),
            label=str(profile["label"]),
            bindings={
                "image_profile": profile_name,
                "image_profile_identity": config.profile_identity("image", profile_name),
                "build_identity": build_identity,
                "run_spec_identity": common.value_identity(run_spec),
            },
        )
    finally:
        shutil.rmtree(source_root, ignore_errors=True)
        shutil.rmtree(image_dir / f".build-inputs.{nonce}", ignore_errors=True)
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


def _build_result_is_reusable(
    path: Path,
    profile: str,
    identity: str,
    namespace: build_output.BuildOutputNamespace,
) -> bool:
    try:
        with build_output.namespace_lock(namespace, exclusive=False):
            result = _read_json(path)
            if result.get("status") != "PASS" or result.get("profile") != profile or result.get("build_identity") != identity:
                return False
            output_namespace = result.get("build_output_namespace")
            if not isinstance(output_namespace, dict) \
                    or output_namespace.get("identity") != namespace.identity \
                    or output_namespace.get("record") != namespace.record:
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
            "schema": "scaffold.image-transaction.v2",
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
