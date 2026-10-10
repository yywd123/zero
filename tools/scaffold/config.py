from __future__ import annotations

from pathlib import Path
import re
import tomllib

import common
import integration_manifest
import prepare_model


class ConfigError(ValueError):
    pass


def _merge_condition_tables(parent: object, child: object, profile: str) -> dict[str, object]:
    if parent is None:
        parent = {}
    if child is None:
        child = {}
    if not isinstance(parent, dict) or not isinstance(child, dict):
        raise ConfigError(f"debug.{profile}.conditions must be a table")
    merged: dict[str, object] = dict(parent)
    for condition_id, condition in child.items():
        if not isinstance(condition_id, str) or not condition_id:
            raise ConfigError(f"debug.{profile}.conditions has invalid condition ID")
        if isinstance(condition, dict) and condition.get("remove") is True:
            if set(condition) != {"remove"}:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.remove cannot have other fields"
                )
            merged.pop(condition_id, None)
            continue
        if not isinstance(condition, dict):
            raise ConfigError(f"debug.{profile}.conditions.{condition_id} must be a table")
        inherited = merged.get(condition_id, {})
        if not isinstance(inherited, dict):
            raise ConfigError(f"debug.{profile}.conditions.{condition_id} inheritance is not a table")
        resolved = dict(inherited)
        resolved.update(condition)
        merged[condition_id] = resolved
    return merged


def _validate_conditions(profile: str, conditions: object) -> dict[str, object]:
    if not isinstance(conditions, dict):
        raise ConfigError(f"debug.{profile}.conditions must be a table")
    result: dict[str, object] = {}
    for condition_id, condition in conditions.items():
        if not isinstance(condition_id, str) or not condition_id:
            raise ConfigError(f"debug.{profile}.conditions has invalid condition ID")
        if not isinstance(condition, dict):
            raise ConfigError(f"debug.{profile}.conditions.{condition_id} must be a table")
        for key in ("source", "parser"):
            if not isinstance(condition.get(key), str) or not condition[key]:
                raise ConfigError(f"debug.{profile}.conditions.{condition_id}.{key} must be a non-empty string")
        parser = condition["parser"]
        terminal_parsers = {
            "terminal-dump.v1", "dump-text.v1", "diagnostic-record.v1",
            "message-record.v1",
        }
        if parser in terminal_parsers and condition["source"] != "terminal.dump":
            raise ConfigError(
                f"debug.{profile}.conditions.{condition_id}.source must be terminal.dump"
            )
        if parser == "terminal-dump.v1":
            for key in ("field", "match_policy"):
                if not isinstance(condition.get(key), str) or not condition[key]:
                    raise ConfigError(
                        f"debug.{profile}.conditions.{condition_id}.{key} must be a non-empty string"
                    )
            if "match_data" not in condition:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.match_data is required"
                )
            if condition["match_policy"] not in {
                "equals", "not-equals", "one-of", "none-of", "greater-than", "less-than",
            }:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.match_policy is unsupported"
                )
        elif parser == "dump-text.v1":
            record_policy = condition.get("record_match_policy", "contains")
            if not isinstance(record_policy, str) or record_policy not in {"contains", "exact"}:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.record_match_policy is unsupported")
            for key in ("section", "record", "match_policy"):
                if not isinstance(condition.get(key), str) or not condition[key]:
                    raise ConfigError(
                        f"debug.{profile}.conditions.{condition_id}.{key} must be a non-empty string"
                    )
            if "match_data" not in condition:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.match_data is required"
                )
            if condition["match_policy"] not in {
                "equals", "not-equals", "one-of", "none-of", "greater-than", "less-than",
            }:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.match_policy is unsupported"
                )
        elif parser in {"test-catalog.v1", "text-records.v1", "file-identity.v1"}:
            if not isinstance(condition.get("match_policy"), str) or not condition["match_policy"]:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.match_policy must be a non-empty string"
                )
            if "match_data" not in condition:
                raise ConfigError(f"debug.{profile}.conditions.{condition_id}.match_data is required")
            allowed = {
                "test-catalog.v1": {"catalog-complete"},
                "text-records.v1": {"equals"},
                "file-identity.v1": {"fields-equal"},
            }[parser]
            if condition["match_policy"] not in allowed:
                raise ConfigError(f"debug.{profile}.conditions.{condition_id}.match_policy is unsupported")
        elif parser in {"diagnostic-record.v1", "message-record.v1"}:
            symbol = "event" if parser == "diagnostic-record.v1" else "message"
            if not isinstance(condition.get(symbol), str) or not condition[symbol]:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.{symbol} must be a non-empty string")
            if condition.get("match_policy") not in {
                    "equals", "not-equals", "one-of", "none-of",
                    "greater-than", "less-than"}:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.match_policy is unsupported")
            if "match_data" not in condition:
                raise ConfigError(
                    f"debug.{profile}.conditions.{condition_id}.match_data is required")
            numeric_fields = ("status", "flags_all", "flags_none",
                              "arg0", "arg1", "arg2", "arg3")
            if parser == "message-record.v1":
                numeric_fields = ("source_id", "flags_all", "flags_none",
                                  "arg0", "arg1", "arg2", "arg3")
            for key in numeric_fields:
                if key in condition and (
                        not isinstance(condition[key], int)
                        or isinstance(condition[key], bool)):
                    raise ConfigError(
                        f"debug.{profile}.conditions.{condition_id}.{key} must be an integer")
        else:
            raise ConfigError(f"debug.{profile}.conditions.{condition_id}.parser is unsupported")
        required = condition.get("required", True)
        if not isinstance(required, bool):
            raise ConfigError(f"debug.{profile}.conditions.{condition_id}.required must be boolean")
        resolved = dict(condition)
        resolved["required"] = required
        result[condition_id] = resolved
    return result


def matrix_profile(name: str) -> dict[str, object]:
    value = load()
    matrices = value.get("matrix", {})
    if not isinstance(matrices, dict):
        raise ConfigError("matrix must be a table")
    profile = matrices.get(name)
    if not isinstance(profile, dict):
        raise _unknown_profile("matrix", name, matrices)
    if profile.get("schema") != "scaffold.debug-matrix.v1":
        raise ConfigError(f"matrix.{name}.schema is unsupported")
    if not isinstance(profile.get("profile"), str) or not profile["profile"]:
        raise ConfigError(f"matrix.{name}.profile must be a non-empty debug profile")
    debug = debug_profile(str(profile["profile"]))
    if profile.get("execution", "sequential") != "sequential":
        raise ConfigError(f"matrix.{name}.execution must be sequential")
    if profile.get("failure_policy", "fail-fast") not in ("continue", "fail-fast"):
        raise ConfigError(f"matrix.{name}.failure_policy is invalid")
    parameters = profile.get("parameters")
    if not isinstance(parameters, dict) or not parameters:
        raise ConfigError(f"matrix.{name}.parameters must be a non-empty table")
    if debug.get("kind") == "integration" and isinstance(debug.get("run"), dict):
        supported_parameters = {
            "qemu_accel": ("string", {"tcg", "kvm"}),
            "qemu_cpu": ("string", None),
            "qemu_smp": ("u16", None),
            "qemu_timeout_seconds": ("u32", None),
            "seed": ("u32", None),
            "iterations": ("u32", None),
        }
    elif debug.get("kind") == "host" and debug.get("backend") == "host-unittest":
        supported_parameters = {
            "test_compiler": ("string", {"gcc", "clang"}),
            "test_mode": ("string", {"debug", "release"}),
        }
    else:
        raise ConfigError(f"matrix.{name}.profile does not support matrix parameters")
    for parameter, spec in parameters.items():
        if not isinstance(parameter, str) or not parameter:
            raise ConfigError(f"matrix.{name}.parameters has an invalid name")
        if not isinstance(spec, dict):
            raise ConfigError(f"matrix.{name}.parameters.{parameter} must be a table")
        parameter_type = spec.get("type")
        values = spec.get("values")
        if parameter not in supported_parameters:
            raise ConfigError(f"matrix.{name}.parameters.{parameter} is not a supported RunSpec field")
        expected_type, allowed_values = supported_parameters[parameter]
        if parameter_type != expected_type:
            raise ConfigError(
                f"matrix.{name}.parameters.{parameter}.type must be {expected_type}"
            )
        if parameter_type not in ("u16", "u32", "string", "bool"):
            raise ConfigError(f"matrix.{name}.parameters.{parameter}.type is invalid")
        if not isinstance(values, list) or not values:
            raise ConfigError(f"matrix.{name}.parameters.{parameter}.values must be non-empty")
        for item in values:
            if parameter_type in ("u16", "u32"):
                maximum = 65535 if parameter_type == "u16" else 4294967295
                if not isinstance(item, int) or isinstance(item, bool) or item < 0 or item > maximum:
                    raise ConfigError(f"matrix.{name}.parameters.{parameter} contains invalid {parameter_type}")
            elif parameter_type == "string" and (not isinstance(item, str) or not item):
                raise ConfigError(f"matrix.{name}.parameters.{parameter} contains invalid string")
            elif parameter_type == "bool" and not isinstance(item, bool):
                raise ConfigError(f"matrix.{name}.parameters.{parameter} contains invalid bool")
            if allowed_values is not None and item not in allowed_values:
                raise ConfigError(f"matrix.{name}.parameters.{parameter} contains unsupported value")
    result = dict(profile)
    result["name"] = name
    result["execution"] = profile.get("execution", "sequential")
    result["failure_policy"] = profile.get("failure_policy", "fail-fast")
    return result


def _unknown_profile(kind: str, name: str, profiles: dict[str, object]) -> ConfigError:
    available = "\n".join(
        f"  {profile}" for profile in sorted(str(profile) for profile in profiles)
    )
    return ConfigError(
        f"unknown {kind} profile: {name}\n"
        f"available profiles:\n{available or '  (none)'}"
    )


def load() -> dict[str, object]:
    path = Path(__file__).resolve().parents[2] / "scaffold.toml"
    try:
        with path.open("rb") as stream:
            value = tomllib.load(stream)
    except OSError as error:
        raise ConfigError(f"could not read {path}: {error}") from error
    if value.get("schema") != "scaffold.config.v1":
        raise ConfigError("unsupported Scaffold config schema")
    for section in (
        "defaults", "runtime", "prepare", "check", "release", "build", "image", "debug",
    ):
        if not isinstance(value.get(section), dict):
            raise ConfigError(f"missing config section: {section}")
    defaults = value["defaults"]
    assert isinstance(defaults, dict)
    for key in ("architecture", "build_mode", "compiler"):
        if not isinstance(defaults.get(key), str) or not defaults[key]:
            raise ConfigError(f"defaults.{key} must be a non-empty string")
    runtime = value["runtime"]
    assert isinstance(runtime, dict)
    for key in ("qemu_path",):
        if not isinstance(runtime.get(key), str) or not runtime[key]:
            raise ConfigError(f"runtime.{key} must be a non-empty string")
    return value


def prepare_resources() -> dict[str, prepare_model.ResourceSpec]:
    value = load()
    prepare = value["prepare"]
    assert isinstance(prepare, dict)
    if set(prepare) != {"resources"} or not isinstance(prepare.get("resources"), dict):
        raise ConfigError("prepare must contain only a resources table")
    resources = prepare["resources"]
    assert isinstance(resources, dict)
    if not resources:
        raise ConfigError("prepare.resources must not be empty")
    try:
        return {
            prepare_model.canonical_resource_name(name):
                prepare_model.parse_resource_spec(name, spec)
            for name, spec in resources.items()
        }
    except prepare_model.PrepareModelError as error:
        raise ConfigError(f"invalid prepare resource: {error}") from error


def build_profile(name: str) -> dict[str, object]:
    value = load()
    profiles = value["build"]
    assert isinstance(profiles, dict)
    profile = profiles.get(name)
    if not isinstance(profile, dict):
        raise _unknown_profile("build", name, profiles)
    defaults = value["defaults"]
    assert isinstance(defaults, dict)
    merged = dict(defaults)
    merged.update(profile)
    if not isinstance(merged.get("personality"), str):
        raise ConfigError(f"build.{name}.personality must be a string")
    if not isinstance(merged.get("make_target"), str):
        raise ConfigError(f"build.{name}.make_target must be a string")
    if not isinstance(merged.get("artifacts"), list) or not merged["artifacts"]:
        raise ConfigError(f"build.{name}.artifacts must be a non-empty array")
    roles: set[str] = set()
    for item in merged["artifacts"]:
        if not isinstance(item, dict) or not isinstance(item.get("role"), str) or not isinstance(item.get("path"), str):
            raise ConfigError(f"build.{name}.artifacts must contain role/path tables")
        if not item["role"] or not item["path"] or item["role"] in roles:
            raise ConfigError(f"build.{name}.artifacts contains an empty or duplicate role")
        if not re.fullmatch(r"[a-z0-9-]+", item["role"]):
            raise ConfigError(f"build.{name}.artifacts contains an invalid role")
        if not re.fullmatch(r"\{object_dir\}/[A-Za-z0-9_./-]+", item["path"]) and not (
                item["role"] == "root-bundle" and
                re.fullmatch(r"\{bundle_object_dir\}/[A-Za-z0-9_./-]+", item["path"])):
            raise ConfigError(
                f"build.{name}.artifacts paths must be relative to {{object_dir}}"
            )
        roles.add(item["role"])
    if not isinstance(merged.get("make_vars", {}), dict):
        raise ConfigError(f"build.{name}.make_vars must be a table")
    for key in ("validation", "debug_validation", "release_validation"):
        validation_targets = merged.get(key, [])
        if not isinstance(validation_targets, list) or not all(
            isinstance(target, str) and target for target in validation_targets
        ):
            raise ConfigError(f"build.{name}.{key} must be a non-empty validation ID array")
        if len(validation_targets) != len(set(validation_targets)):
            raise ConfigError(f"build.{name}.{key} contains duplicates")
    merged["name"] = name
    return merged


def check_profile(name: str) -> dict[str, object]:
    value = load()
    profiles = value["check"]
    assert isinstance(profiles, dict)
    profile = profiles.get(name)
    if not isinstance(profile, dict):
        raise _unknown_profile("check", name, profiles)
    result = dict(profile)
    timeout = result.get("timeout_seconds")
    checks = result.get("checks")
    if not isinstance(timeout, int) or timeout <= 0:
        raise ConfigError(f"check.{name}.timeout_seconds must be a positive integer")
    if not isinstance(checks, list) or not checks \
            or not all(isinstance(checker, str) and checker for checker in checks):
        raise ConfigError(f"check.{name}.checks must be a non-empty checker ID array")
    if len(checks) != len(set(checks)):
        raise ConfigError(f"check.{name}.checks contains duplicates")
    result["name"] = name
    return result


def release_profile(name: str) -> dict[str, object]:
    value = load()
    profiles = value["release"]
    assert isinstance(profiles, dict)
    profile = profiles.get(name)
    if not isinstance(profile, dict):
        raise _unknown_profile("release", name, profiles)
    result = dict(profile)
    runtime = value["runtime"]
    assert isinstance(runtime, dict)
    result.setdefault("qemu_path", runtime["qemu_path"])
    if "ovmf_path" in result:
        raise ConfigError(f"release.{name}.ovmf_path is not allowed")
    resources = prepare_resources()
    if not isinstance(result.get("require_clean"), bool):
        raise ConfigError(f"release.{name}.require_clean must be boolean")
    steps = result.get("steps")
    if not isinstance(steps, list) or not steps:
        raise ConfigError(f"release.{name}.steps must be a non-empty array")
    ids: set[str] = set()
    for step in steps:
        if not isinstance(step, dict):
            raise ConfigError(f"release.{name}.steps must contain tables")
        step_id = step.get("id")
        kind = step.get("kind")
        timeout = step.get("timeout_seconds")
        if not isinstance(step_id, str) or not step_id or step_id in ids:
            raise ConfigError(f"release.{name}.steps contains an empty or duplicate id")
        if kind not in ("check", "build", "debug", "matrix", "production-artifacts", "production-smoke"):
            raise ConfigError(f"release.{name}.step {step_id} has invalid kind")
        if not isinstance(timeout, int) or timeout <= 0:
            raise ConfigError(f"release.{name}.step {step_id} timeout must be positive")
        if not isinstance(step.get("target_profile"), str) or not step["target_profile"]:
            raise ConfigError(f"release.{name}.step {step_id} requires target_profile")
        prerequisites = step.get("prerequisites", [])
        if not isinstance(prerequisites, list) or not all(
            isinstance(item, str) and item for item in prerequisites
        ) or len(prerequisites) != len(set(prerequisites)):
            raise ConfigError(
                f"release.{name}.step {step_id}.prerequisites must be a unique string array"
            )
        step["prerequisites"] = list(prerequisites)
        if kind == "build":
            if step.get("build_mode", "release") not in ("debug", "release"):
                raise ConfigError(f"release.{name}.step {step_id} has invalid build mode")
            if not isinstance(step.get("compiler", "gcc"), str) or not step.get("compiler", "gcc"):
                raise ConfigError(f"release.{name}.step {step_id} has invalid compiler")
            if not isinstance(step.get("force", False), bool):
                raise ConfigError(f"release.{name}.step {step_id} force must be boolean")
        if kind in ("debug", "matrix") and step.get("build_policy", "ensure") not in ("ensure", "reuse", "never"):
            raise ConfigError(f"release.{name}.step {step_id} has invalid build policy")
        if kind == "matrix":
            filters = step.get("filters", [])
            if not isinstance(filters, list) or not all(isinstance(item, str) and item for item in filters):
                raise ConfigError(f"release.{name}.step {step_id} filters must be a string array")
        qemu_step = kind == "production-smoke"
        if kind == "debug":
            target_debug = debug_profile(str(step["target_profile"]))
            qemu_step = target_debug.get("kind") != "host"
            if qemu_step and str(step["target_profile"]) in {
                "qemu-integration-auto-prepare",
                "qemu-integration-auto-prepare-offline",
            }:
                raise ConfigError(
                    f"release.{name}.step {step_id} must not select an Auto Prepare profile"
                )
        elif kind == "matrix":
            matrix = matrix_profile(str(step["target_profile"]))
            target_debug = debug_profile(str(matrix["profile"]))
            qemu_step = target_debug.get("kind") != "host"
            if qemu_step and str(matrix["profile"]) in {
                "qemu-integration-auto-prepare",
                "qemu-integration-auto-prepare-offline",
            }:
                raise ConfigError(
                    f"release.{name}.step {step_id} must not select an Auto Prepare matrix"
                )
        raw_inputs = step.get("execution_inputs")
        if qemu_step:
            try:
                execution_inputs = prepare_model.validate_execution_inputs(
                    raw_inputs, resources, allow_release_readonly=True,
                )
            except prepare_model.PrepareModelError as error:
                raise ConfigError(
                    f"release.{name}.step {step_id}.execution_inputs is invalid: {error}"
                ) from error
            firmware = execution_inputs.get("firmware")
            if set(execution_inputs) != {"firmware"} \
                    or not isinstance(
                        firmware, prepare_model.ReleaseReadonlyPreparedResourceInput,
                    ) or firmware.resource != "ovmf" \
                    or firmware.consumer_role != "qemu-pflash-code":
                raise ConfigError(
                    f"release.{name}.step {step_id} requires a closed Release firmware input"
                )
            step["execution_inputs"] = {
                "firmware": dict(vars(firmware)),
            }
        elif raw_inputs is not None:
            raise ConfigError(
                f"release.{name}.step {step_id} must not declare execution inputs"
            )
        ids.add(step_id)
    by_id = {str(step["id"]): step for step in steps}
    for step in steps:
        step_id = str(step["id"])
        for prerequisite in step["prerequisites"]:
            if prerequisite not in by_id:
                raise ConfigError(
                    f"release.{name}.step {step_id} has unknown prerequisite {prerequisite}"
                )
        if step["kind"] == "production-smoke":
            expected_build = {
                "generic": "production-generic-acceptance",
                "device-acceptance": "production-device-acceptance-completion",
            }.get(str(step["target_profile"]))
            matching = [
                prerequisite for prerequisite in step["prerequisites"]
                if by_id[prerequisite]["kind"] == "production-artifacts"
                and by_id[prerequisite]["target_profile"] == expected_build
            ]
            if expected_build is None or len(matching) != 1:
                raise ConfigError(
                    f"release.{name}.step {step_id} requires its corresponding "
                    "production-artifacts prerequisite"
                )

    visiting: set[str] = set()
    visited: set[str] = set()

    def visit(step_id: str) -> None:
        if step_id in visiting:
            raise ConfigError(f"release.{name} prerequisite cycle includes {step_id}")
        if step_id in visited:
            return
        visiting.add(step_id)
        for prerequisite in by_id[step_id]["prerequisites"]:
            visit(prerequisite)
        visiting.remove(step_id)
        visited.add(step_id)

    for step_id in by_id:
        visit(step_id)
    excluded = result.get("excluded", [])
    if not isinstance(excluded, list) or not all(
        isinstance(item, dict) and isinstance(item.get("id"), str) and isinstance(item.get("reason"), str)
        for item in excluded
    ):
        raise ConfigError(f"release.{name}.excluded must contain id/reason tables")
    result["name"] = name
    for key in ("qemu_path",):
        if not isinstance(result.get(key), str) or not result[key]:
            raise ConfigError(f"release.{name}.{key} must be a non-empty string")
    return result


def profile_identity(kind: str, name: str) -> str:
    value = load()
    profiles = value[kind]
    assert isinstance(profiles, dict)
    profile = profiles.get(name)
    if not isinstance(profile, dict):
        raise _unknown_profile(kind, name, profiles)
    if kind == "debug":
        profile = debug_profile(name)
        profile.pop("name", None)
    elif kind == "release":
        profile = release_profile(name)
        profile.pop("name", None)
    return common.value_identity({"schema": value["schema"], "kind": kind, "name": name, "profile": profile, "defaults": value["defaults"]})


def image_profile(name: str) -> dict[str, object]:
    value = load()
    profiles = value["image"]
    assert isinstance(profiles, dict)
    profile = profiles.get(name)
    if not isinstance(profile, dict):
        raise _unknown_profile("image", name, profiles)
    result = dict(profile)
    for key in ("build", "debug_profile", "format", "label"):
        if not isinstance(result.get(key), str) or not result[key]:
            raise ConfigError(f"image.{name}.{key} must be a non-empty string")
    if result["format"] != "fat32-esp":
        raise ConfigError(f"image.{name}.format is unsupported")
    if not isinstance(result.get("capacity_bytes"), int) or result["capacity_bytes"] <= 0:
        raise ConfigError(f"image.{name}.capacity_bytes must be a positive integer")
    members = result.get("members")
    if not isinstance(members, list) or not members:
        raise ConfigError(f"image.{name}.members must be a non-empty array")
    roles: set[str] = set()
    for member in members:
        if not isinstance(member, dict):
            raise ConfigError(f"image.{name}.members must contain tables")
        role = member.get("member_role")
        image_path = member.get("image_path")
        sources = int(isinstance(member.get("source_role"), str)) + int(isinstance(member.get("generator"), str))
        if not isinstance(role, str) or not role or role in roles:
            raise ConfigError(f"image.{name}.members contains an empty or duplicate member_role")
        if not isinstance(image_path, str) or not image_path or sources != 1:
            raise ConfigError(f"image.{name}.members require image_path and exactly one source_role or generator")
        roles.add(role)
    result["name"] = name
    return result


def debug_profile(name: str, _stack: tuple[str, ...] = ()) -> dict[str, object]:
    value = load()
    profiles = value["debug"]
    assert isinstance(profiles, dict)
    profile = profiles.get(name)
    if not isinstance(profile, dict):
        raise _unknown_profile("debug", name, profiles)
    if name in _stack:
        raise ConfigError(f"debug profile inheritance cycle: {' -> '.join((*_stack, name))}")
    parent_name = profile.get("extends")
    if parent_name is not None:
        if not isinstance(parent_name, str) or not parent_name:
            raise ConfigError(f"debug.{name}.extends must be a non-empty string")
        result = debug_profile(parent_name, (*_stack, name))
        result.pop("name", None)
        parent_run = result.get("run")
        child_run = profile.get("run")
        parent_conditions = result.get("conditions")
        child_conditions = profile.get("conditions")
        parent_inputs = result.get("execution_inputs")
        child_inputs = profile.get("execution_inputs")
        result.update({
            key: item for key, item in profile.items()
            if key not in ("extends", "run", "execution_inputs")
        })
        if parent_inputs is not None or child_inputs is not None:
            try:
                result["execution_inputs"] = prepare_model.inherit_execution_inputs(
                    parent_inputs if isinstance(parent_inputs, dict) else None,
                    child_inputs if isinstance(child_inputs, dict) else None,
                )
            except prepare_model.PrepareModelError as error:
                raise ConfigError(
                    f"debug.{name}.execution_inputs is invalid: {error}"
                ) from error
        if parent_conditions is not None or child_conditions is not None:
            result["conditions"] = _merge_condition_tables(parent_conditions, child_conditions, name)
        if child_run is not None:
            if not isinstance(child_run, dict) or not isinstance(parent_run, dict):
                raise ConfigError(f"debug.{name}.run inheritance requires tables")
            merged_run = dict(parent_run)
            merged_run.update(child_run)
            result["run"] = merged_run
    else:
        result = dict(profile)
    if "conditions" in result:
        result["conditions"] = _validate_conditions(name, result["conditions"])
    defaults = value["defaults"]
    assert isinstance(defaults, dict)
    result.setdefault("compiler", defaults["compiler"])
    result.setdefault("build_mode", defaults["build_mode"])
    debug_kind = result.get("kind", "runner")
    if debug_kind not in ("runner", "integration", "host", "production-smoke"):
        raise ConfigError(f"debug.{name}.kind is invalid")
    if debug_kind != "host" and (not isinstance(result.get("build"), str) or not result["build"]):
        raise ConfigError(f"debug.{name}.build must be a non-empty string")
    if debug_kind != "host":
        runtime = value["runtime"]
        assert isinstance(runtime, dict)
        result.setdefault("qemu_path", runtime["qemu_path"])
        if "execution_inputs" not in result:
            result.setdefault("ovmf_path", runtime.get("ovmf_path"))
    if not isinstance(result.get("compiler"), str) or not result["compiler"]:
        raise ConfigError(f"debug.{name}.compiler must be a non-empty string")
    if result.get("build_mode") not in ("debug", "release"):
        raise ConfigError(f"debug.{name}.build_mode must be debug or release")
    backend = result.get("backend")
    if not isinstance(backend, str) or not backend:
        raise ConfigError(f"debug.{name}.backend must be a non-empty Scaffold backend ID")
    if "runner" in result:
        raise ConfigError(f"debug.{name}.runner is not allowed; use backend and typed inputs")
    policy = result.get("build_policy", "ensure")
    if policy not in ("ensure", "reuse", "never"):
        raise ConfigError(f"debug.{name}.build_policy is invalid")
    result["build_policy"] = policy
    timeout = result.get("timeout_seconds", 1800)
    if not isinstance(timeout, int) or timeout <= 0:
        raise ConfigError(f"debug.{name}.timeout_seconds must be a positive integer")
    result["timeout_seconds"] = timeout
    if debug_kind != "host":
        if not isinstance(result.get("qemu_path"), str) or not result["qemu_path"]:
            raise ConfigError(f"debug.{name}.qemu_path must be a non-empty string")
        raw_inputs = result.get("execution_inputs")
        if raw_inputs is not None:
            try:
                inputs = prepare_model.validate_execution_inputs(
                    raw_inputs, prepare_resources(),
                )
            except prepare_model.PrepareModelError as error:
                raise ConfigError(
                    f"debug.{name}.execution_inputs is invalid: {error}"
                ) from error
            prepared = any(
                isinstance(binding, prepare_model.PreparedResourceInput)
                for binding in inputs.values()
            )
            if prepared and name not in {
                "qemu-integration-auto-prepare",
                "qemu-integration-auto-prepare-offline",
            }:
                raise ConfigError(
                    f"debug.{name} is not authorized to own a prepared resource"
                )
            firmware = inputs.get("firmware")
            if isinstance(firmware, prepare_model.ManualWorkspaceInput):
                result["ovmf_path"] = firmware.path
            elif isinstance(firmware, prepare_model.PreparedResourceInput):
                result.pop("ovmf_path", None)
            result["execution_inputs"] = {
                slot: dict(vars(binding)) for slot, binding in inputs.items()
            }
        elif not isinstance(result.get("ovmf_path"), str) or not result["ovmf_path"]:
            raise ConfigError(f"debug.{name}.ovmf_path must be a non-empty string")
    if name in {"qemu-integration-auto-prepare", "qemu-integration-auto-prepare-offline"}:
        expected = ("ensure", "allow-https") \
            if name == "qemu-integration-auto-prepare" else ("reuse", "deny")
        if (result.get("prepare_policy"), result.get("network_policy")) != expected:
            raise ConfigError(f"debug.{name} has invalid fixed Prepare policy")
    environment = result.get("environment", {})
    if not isinstance(environment, dict) or not all(
        isinstance(key, str) and key and isinstance(value, str)
        for key, value in environment.items()
    ):
        raise ConfigError(f"debug.{name}.environment must contain string key/value pairs")
    run = result.get("run")
    if run is not None:
        result["run"] = normalize_debug_run(name, run)
    result["name"] = name
    return result


def normalize_debug_run(name: str, run: object) -> dict[str, object]:
    if not isinstance(run, dict):
        raise ConfigError(f"debug.{name}.run must be a table")
    result = dict(run)
    defaults: dict[str, object] = {
        "test_profile": "active",
        "iterations": 1,
        "seed": None,
        "inject": [],
        "qemu_accel": "tcg",
        "qemu_cpu": "max",
        "qemu_smp": 4,
        "qemu_timeout_seconds": 120,
        "oracle_kind": "pass",
        "fatal_trigger": "",
        "fatal_panic": "",
        "require_fatal_ack": True,
        "fatal_target_policy": "none",
        "expected_fatal_targets": 0,
    }
    for key, value in defaults.items():
        result.setdefault(key, value)
    if "discovered_test_count" in result:
        if not isinstance(result["discovered_test_count"], int) or result["discovered_test_count"] <= 0:
            raise ConfigError(f"debug.{name}.run.discovered_test_count must be positive")
    for key in (
        "test_profile", "iterations", "seed", "inject",
        "qemu_accel", "qemu_cpu", "qemu_smp",
        "qemu_timeout_seconds", "oracle_kind",
        "fatal_trigger", "fatal_panic", "require_fatal_ack",
        "fatal_target_policy", "expected_fatal_targets",
    ):
        if key not in result:
            raise ConfigError(f"debug.{name}.run.{key} is required")
    if not isinstance(result["test_profile"], str) or not result["test_profile"]:
        raise ConfigError(f"debug.{name}.run.test_profile must be a non-empty string")
    for key in ("iterations", "qemu_smp",
            "qemu_timeout_seconds", "expected_fatal_targets"):
        if not isinstance(result[key], int) or result[key] < 0:
            raise ConfigError(f"debug.{name}.run.{key} must be a non-negative integer")
    if result["iterations"] == 0 or result["qemu_smp"] == 0 or result["qemu_timeout_seconds"] == 0:
        raise ConfigError(
            f"debug.{name}.run iterations, qemu_smp and "
            "qemu_timeout_seconds must be positive"
        )
    if result["seed"] is not None and (
            not isinstance(result["seed"], int) or isinstance(result["seed"], bool)
            or result["seed"] < 0 or result["seed"] > 0xFFFFFFFF):
        raise ConfigError(f"debug.{name}.run.seed must be a u32 when specified")
    if not isinstance(result["inject"], list) or not all(
            isinstance(item, str) and item for item in result["inject"]):
        raise ConfigError(f"debug.{name}.run.inject must be a string array")
    if len(result["inject"]) != len(set(result["inject"])):
        raise ConfigError(f"debug.{name}.run.inject contains duplicates")
    unknown_injections = [item for item in result["inject"]
                          if item not in integration_manifest.INJECTIONS]
    if unknown_injections:
        raise ConfigError(
            f"debug.{name}.run.inject contains unsupported names: {unknown_injections}")
    if result["qemu_smp"] > 256:
        raise ConfigError(f"debug.{name}.run.qemu_smp must be in [1, 256]")
    if result["qemu_timeout_seconds"] > 2147483647:
        raise ConfigError(
            f"debug.{name}.run.qemu_timeout_seconds must be in [1, 2147483647]"
        )
    if result["qemu_accel"] not in ("tcg", "kvm"):
        raise ConfigError(f"debug.{name}.run.qemu_accel must be tcg or kvm")
    if not isinstance(result["qemu_cpu"], str) or not result["qemu_cpu"]:
        raise ConfigError(f"debug.{name}.run.qemu_cpu must be a non-empty string")
    if result["oracle_kind"] not in ("pass", "fatal-stop", "fatal-uart-busy"):
        raise ConfigError(f"debug.{name}.run.oracle_kind is invalid")
    for key in ("require_fatal_ack",):
        if not isinstance(result[key], bool):
            raise ConfigError(f"debug.{name}.run.{key} must be boolean")
    for key in ("fatal_trigger", "fatal_panic"):
        if not isinstance(result[key], str):
            raise ConfigError(f"debug.{name}.run.{key} must be a string")
    policy = result["fatal_target_policy"]
    if policy not in ("none", "all-remote", "fixed"):
        raise ConfigError(f"debug.{name}.run.fatal_target_policy is invalid")
    if policy == "all-remote":
        result["expected_fatal_targets"] = int(result["qemu_smp"]) - 1
    elif policy == "none":
        result["expected_fatal_targets"] = 0
    if policy == "fixed" and result["expected_fatal_targets"] >= result["qemu_smp"]:
        raise ConfigError(
            f"debug.{name}.run fixed fatal targets must be fewer than qemu_smp"
        )
    if result["oracle_kind"] == "fatal-stop" and (
            not result["fatal_trigger"] or not result["fatal_panic"]):
        raise ConfigError(f"debug.{name}.run fatal-stop requires trigger and panic markers")
    if result["oracle_kind"] == "fatal-stop" and result["require_fatal_ack"] \
            and result["expected_fatal_targets"] == 0:
        raise ConfigError(
            f"debug.{name}.run fatal-stop ACK gate requires expected_fatal_targets"
        )
    if result["oracle_kind"] == "fatal-uart-busy" \
            and result["inject"] != ["fatal-uart-busy"]:
        raise ConfigError(
            f"debug.{name}.run fatal-uart-busy requires exactly its named injection"
        )
    return result
