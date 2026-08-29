from __future__ import annotations

import argparse
import itertools
from collections.abc import Callable
from pathlib import Path
from typing import TYPE_CHECKING

import common
import config
import debug

if TYPE_CHECKING:
    import prepared_input


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("debug-matrix", help="run a declared debug matrix")
    parser.add_argument("profile")
    parser.add_argument("--output", choices=("live", "on-failure", "quiet"), default="live")
    parser.add_argument(
        "--filter", action="append", default=[], metavar="FACTOR=VALUES",
        help="select declared factor values; repeat for multiple factors",
    )
    parser.add_argument(
        "--continue-on-error", action="store_true",
        help="run all selected instances instead of stopping at the first failure",
    )


def _instances(matrix: dict[str, object], filters: list[str] | None = None) -> list[dict[str, object]]:
    parameters = matrix["parameters"]
    assert isinstance(parameters, dict)
    selected = _selected_values(parameters, filters or [])
    names = list(parameters)
    values = []
    for name in names:
        spec = parameters[name]
        assert isinstance(spec, dict)
        items = selected.get(name, spec["values"])
        assert isinstance(items, list)
        values.append(items)
    instances = [dict(zip(names, combination)) for combination in itertools.product(*values)]
    exclude = matrix.get("exclude", [])
    assert isinstance(exclude, list)
    return [
        instance for instance in instances
        if not any(
            isinstance(rule, dict)
            and all(instance.get(name) == value for name, value in rule.items())
            for rule in exclude
        )
    ]


def _selected_values(parameters: dict[str, object], filters: list[str]) -> dict[str, list[object]]:
    selected: dict[str, list[object]] = {}
    for expression in filters:
        name, separator, text = expression.partition("=")
        if not separator or not name or not text or name not in parameters:
            raise config.ConfigError(f"invalid matrix filter: {expression}")
        spec = parameters[name]
        assert isinstance(spec, dict)
        declared = spec["values"]
        assert isinstance(declared, list)
        raw_values = [text] if text in declared else text.split(",")
        values = [_typed_filter_value(str(spec["type"]), value) for value in raw_values]
        if any(value not in declared for value in values):
            raise config.ConfigError(f"matrix filter selects undeclared value: {expression}")
        bucket = selected.setdefault(name, [])
        bucket.extend(value for value in values if value not in bucket)
    return selected


def _typed_filter_value(parameter_type: str, value: str) -> object:
    if parameter_type in ("u16", "u32"):
        try:
            return int(value, 0)
        except ValueError as error:
            raise config.ConfigError(f"matrix filter value is not {parameter_type}: {value}") from error
    if parameter_type == "bool":
        if value not in ("true", "false"):
            raise config.ConfigError(f"matrix filter value is not bool: {value}")
        return value == "true"
    return value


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
        "test_compiler": None,
        "test_mode": None,
        "launch_gdb_on_fault": False,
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


def consumer_key(prefix: str, index: int, overrides: dict[str, object]) -> str:
    return f"{prefix}/instance-{index:04d}-{common.value_identity(overrides)[:16]}"


def run(
    argument: argparse.Namespace,
    *,
    release_firmware_factory: Callable[[str], prepared_input.PreparedInput] | None = None,
    release_consumer_prefix: str | None = None,
    release_execution_inputs: dict[str, object] | None = None,
) -> int:
    try:
        matrix = config.matrix_profile(argument.profile)
        instances = _instances(matrix, list(getattr(argument, "filter", [])))
    except config.ConfigError as error:
        print(f"matrix: {error}")
        return 1
    profile = str(matrix["profile"])
    failure_policy = "continue" if getattr(argument, "continue_on_error", False) \
        else str(matrix["failure_policy"])
    results: list[dict[str, object]] = []
    argument.instance_results = results
    overall = 0
    for index, overrides in enumerate(instances, start=1):
        print(f"matrix {argument.profile}: instance {index}/{len(instances)} {overrides}", flush=True)
        namespace = _override_namespace(overrides, str(argument.output))
        namespace.profile = profile
        key = consumer_key(
            release_consumer_prefix or str(argument.profile), index, overrides,
        )
        firmware = None
        error = None
        primary_interrupt: KeyboardInterrupt | None = None
        try:
            if release_firmware_factory is not None:
                firmware = release_firmware_factory(key)
            status = debug.run(
                namespace, release_firmware=firmware,
                release_execution_inputs=release_execution_inputs,
            )
        except KeyboardInterrupt as failure:
            status = 1
            error = "INTERRUPTED"
            primary_interrupt = failure
        except (OSError, RuntimeError) as failure:
            status = 1
            error = str(failure)
        if firmware is not None:
            try:
                firmware.close()
            except KeyboardInterrupt as failure:
                if primary_interrupt is None:
                    primary_interrupt = failure
                    error = "INTERRUPTED"
                status = 1
            except (OSError, RuntimeError):
                status = 1
                error = "HANDOFF_ERROR"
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
        if release_firmware_factory is not None:
            item.update(
                consumer_key=key,
                firmware_evidence=getattr(namespace, "firmware_evidence", None),
            )
        if error is not None:
            item["error"] = error
        results.append(item)
        if primary_interrupt is not None:
            raise primary_interrupt
        if status != 0:
            overall = 1
            if failure_policy == "fail-fast":
                break
    result = {
        "schema": "scaffold.debug-matrix-result.v1",
        "matrix": argument.profile,
        "profile": profile,
        "execution": matrix["execution"],
        "failure_policy": failure_policy,
        "filters": list(getattr(argument, "filter", [])),
        "instances": results,
        "status": "PASS" if overall == 0 and len(results) == len(instances) else "FAIL",
    }
    result["identity"] = common.value_identity(result)
    result_dir = common.REPO_ROOT / "output" / "scaffold-results" / "matrix"
    result_dir.mkdir(parents=True, exist_ok=True)
    path = result_dir / f"{result['identity']}.json"
    common.write_json(path, result)
    relative_path = path.relative_to(common.REPO_ROOT)
    print(
        f"matrix {argument.profile}: {result['status']} "
        f"executed={len(results)}/{len(instances)} policy={failure_policy}"
    )
    print(f"result: {relative_path}")
    return overall
