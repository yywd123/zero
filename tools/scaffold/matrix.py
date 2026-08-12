from __future__ import annotations

import argparse
import itertools
from pathlib import Path

import common
import config
import debug


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("debug-matrix", help="run a declared debug matrix")
    parser.add_argument("profile")
    parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")


def _instances(matrix: dict[str, object]) -> list[dict[str, object]]:
    parameters = matrix["parameters"]
    assert isinstance(parameters, dict)
    names = list(parameters)
    values = []
    for name in names:
        spec = parameters[name]
        assert isinstance(spec, dict)
        items = spec["values"]
        assert isinstance(items, list)
        values.append(items)
    return [dict(zip(names, combination)) for combination in itertools.product(*values)]


def _override_namespace(overrides: dict[str, object], output: str) -> argparse.Namespace:
    values: dict[str, object] = {
        "profile": "",
        "build_policy": None,
        "output": output,
        "image_result": None,
        "accel": None,
        "cpu": None,
        "smp": None,
        "qemu_timeout": None,
        "seed": None,
        "iterations": None,
        "inject": None,
    }
    mapping = {
        "qemu_accel": "accel",
        "qemu_cpu": "cpu",
        "qemu_smp": "smp",
        "qemu_timeout_seconds": "qemu_timeout",
        "seed": "seed",
        "iterations": "iterations",
        "inject": "inject",
    }
    for key, value in overrides.items():
        argument_name = mapping.get(key, key)
        if argument_name not in values:
            raise config.ConfigError(f"matrix parameter {key} is not a supported RunSpec field")
        values[argument_name] = value
    return argparse.Namespace(**values)


def run(argument: argparse.Namespace) -> int:
    try:
        matrix = config.matrix_profile(argument.profile)
    except config.ConfigError as error:
        print(f"matrix: {error}")
        return 1
    profile = str(matrix["profile"])
    instances = _instances(matrix)
    results: list[dict[str, object]] = []
    overall = 0
    for index, overrides in enumerate(instances, start=1):
        print(f"matrix {argument.profile}: instance {index}/{len(instances)} {overrides}", flush=True)
        namespace = _override_namespace(overrides, str(argument.output))
        namespace.profile = profile
        status = debug.run(namespace)
        result_path = getattr(namespace, "result_path", None)
        result_manifest = None
        if isinstance(result_path, Path):
            result_manifest = str((result_path / "manifest.json").relative_to(common.REPO_ROOT))
        item = {
            "index": index,
            "overrides": overrides,
            "status": "PASS" if status == 0 else "FAIL",
            "result": result_manifest,
        }
        results.append(item)
        if status != 0:
            overall = 1
            if matrix["failure_policy"] == "fail-fast":
                break
    result = {
        "schema": "scaffold.debug-matrix-result.v1",
        "matrix": argument.profile,
        "profile": profile,
        "execution": matrix["execution"],
        "failure_policy": matrix["failure_policy"],
        "instances": results,
        "status": "PASS" if overall == 0 and len(results) == len(instances) else "FAIL",
    }
    result["identity"] = common.value_identity(result)
    result_dir = common.REPO_ROOT / "output" / "scaffold-results" / "matrix"
    result_dir.mkdir(parents=True, exist_ok=True)
    path = result_dir / f"{argument.profile}.json"
    common.write_json(path, result)
    print(common.canonical_json(result).decode("utf-8"), end="")
    return overall
