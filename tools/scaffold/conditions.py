from __future__ import annotations

import re
from pathlib import Path
from typing import Any

from structured_kv import StructuredKVError, parse_fields


class ConditionError(ValueError):
    pass


def evaluate(
    conditions: object,
    *,
    log_path: Path,
    run_spec: dict[str, object] | None,
    receipt_path: Path | None = None,
    decoded_dump: dict[str, object] | None = None,
) -> list[dict[str, object]]:
    if conditions is None:
        return []
    if not isinstance(conditions, dict):
        raise ConditionError("conditions must be a table")
    log = log_path.read_text(encoding="utf-8", errors="replace") if log_path.is_file() else ""
    results: list[dict[str, object]] = []
    for condition_id, spec in conditions.items():
        if not isinstance(spec, dict):
            raise ConditionError(f"condition {condition_id} must be a table")
        source = str(spec["source"])
        parser = str(spec["parser"])
        policy = spec.get("match_policy")
        match_data = spec.get("match_data")
        required = bool(spec.get("required", True))
        result: dict[str, object] = {
            "condition_id": condition_id,
            "status": "ERROR",
            "source": source,
            "parser": parser,
            "required": required,
            "observed": {},
            "expected": {"policy": policy, "data": match_data},
            "failure_reason": None,
        }
        try:
            if parser == "test-catalog.v1":
                completion = _completion_fields(log)
                discovered = run_spec.get("discovered_test_count") if run_spec else None
                if discovered is None:
                    raise ConditionError("reference unavailable")
                observed = {
                    "executed": completion.get("executed"),
                    "discovered": int(discovered),
                    "failed": completion.get("failures"),
                }
                result["observed"] = observed
                result["expected"] = {"policy": policy, "data": match_data}
                result["status"] = "PASS" if (
                    policy == "catalog-complete"
                    and match_data is True
                    and observed["executed"] == observed["discovered"]
                    and observed["failed"] == 0
                ) else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = "executed test count or failure count does not match catalog"
            elif parser == "text-records.v1":
                record = str(spec.get("record", ""))
                count = sum(1 for line in log.splitlines() if record and record in line)
                result["observed"] = {"record": record, "count": count}
                result["expected"] = {"policy": policy, "data": match_data}
                result["status"] = "PASS" if _matches(count, str(policy), match_data) else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = "record count does not satisfy match policy"
            elif parser == "file-identity.v1":
                receipt = receipt_path.read_text(encoding="utf-8", errors="replace") if receipt_path and receipt_path.is_file() else log
                source = _field(receipt, "payload_source_sha256")
                observed = _field(receipt, "payload_sha256")
                result["observed"] = {"declared_sha256": source, "observed_sha256": observed}
                result["expected"] = {"policy": policy, "data": match_data}
                result["status"] = "PASS" if (
                    policy == "fields-equal"
                    and match_data == ["declared_sha256", "observed_sha256"]
                    and source
                    and source == observed
                ) else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = "payload identity is missing or mismatched"
            elif parser == "fatal-dump.v1":
                if decoded_dump is None:
                    raise ConditionError("decoded fatal dump unavailable")
                field = str(spec.get("field", ""))
                policy = str(spec["match_policy"])
                expected = spec["match_data"]
                observed_value = _lookup(decoded_dump, field)
                result["observed"] = {
                    "field": field, "value": observed_value,
                    "match_policy": policy, "match_data": expected,
                }
                result["expected"] = {"policy": policy, "data": expected}
                result["status"] = "PASS" if _matches(observed_value, policy, expected) else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = "decoded dump field does not satisfy match policy"
            elif parser == "dump-text.v1":
                if decoded_dump is None:
                    raise ConditionError("decoded fatal dump unavailable")
                section_schema = str(spec.get("section", ""))
                record = str(spec.get("record", ""))
                sections = decoded_dump.get("sections")
                if not isinstance(sections, list):
                    raise ConditionError("decoded dump has no sections")
                matches = [section for section in sections
                           if isinstance(section, dict)
                           and section.get("schema") == section_schema]
                if len(matches) != 1:
                    raise ConditionError(
                        f"decoded dump requires exactly one {section_schema} section")
                text = _section_text(matches[0])
                count = sum(1 for line in text.splitlines() if record and record in line)
                policy = str(spec["match_policy"])
                expected = spec["match_data"]
                result["observed"] = {
                    "section": section_schema, "record": record, "count": count,
                }
                result["expected"] = {"policy": policy, "data": expected}
                result["status"] = "PASS" if _matches(count, policy, expected) else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = (
                        f"section record count {count} does not satisfy match policy")
            else:
                raise ConditionError(f"unsupported parser: {parser}")
        except (KeyError, ValueError, ConditionError) as error:
            result["status"] = "ERROR"
            result["failure_reason"] = str(error)
        results.append(result)
    return results


def _section_text(section: dict[str, object]) -> str:
    """Extract readable text from a decoded dump section.

    Supports ring-style ``payload`` objects (``{"text": ...}``), record lists
    (panic/ist sections), and scalar field maps (stop/capture summaries).
    """
    payload = section.get("payload")
    if isinstance(payload, dict) and isinstance(payload.get("text"), str):
        return payload["text"]
    records = section.get("records")
    if isinstance(records, list) and records:
        return "\n".join(str(record) for record in records)
    fields = section.get("fields")
    if isinstance(fields, dict):
        return " ".join(f"{key}={value}" for key, value in fields.items())
    return ""


def _lookup(value: object, path: str) -> Any:
    current = value
    for component in path.split(".") if path else ():
        if isinstance(current, dict) and component in current:
            current = current[component]
        else:
            raise ConditionError(f"decoded dump field is unavailable: {path}")
    return current


def _matches(observed: object, policy: str, expected: object) -> bool:
    if policy == "equals":
        return observed == expected or str(observed) == str(expected)
    if policy == "not-equals":
        return not _matches(observed, "equals", expected)
    if policy in ("one-of", "none-of"):
        if not isinstance(expected, list):
            raise ConditionError(f"match_data must be an array for {policy}")
        matched = any(_matches(observed, "equals", candidate) for candidate in expected)
        return matched if policy == "one-of" else not matched
    if policy in ("greater-than", "less-than"):
        try:
            left = float(observed) if isinstance(observed, str) else observed
            right = float(expected) if isinstance(expected, str) else expected
            if not isinstance(left, (int, float)) or not isinstance(right, (int, float)):
                raise ValueError
        except (TypeError, ValueError) as error:
            raise ConditionError(f"match values must be numeric for {policy}") from error
        return left > right if policy == "greater-than" else left < right
    raise ConditionError(f"unsupported match policy: {policy}")


def _field(text: str, key: str) -> str | None:
    for line in text.splitlines():
        try:
            fields = parse_fields(line)
        except StructuredKVError:
            continue
        value = fields.get(key)
        if isinstance(value, str):
            return value
    return None


def _completion_fields(text: str) -> dict[str, int]:
    lines = [line for line in text.splitlines() if "test: complete " in line]
    if len(lines) != 1:
        raise ConditionError("requires exactly one completion record")
    try:
        completion = lines[0].split("test: complete ", 1)[1]
        fields = parse_fields(completion.rsplit(" PASS", 1)[0])
    except (IndexError, StructuredKVError) as error:
        raise ConditionError("completion record is malformed") from error
    values: dict[str, int] = {}
    for key in ("executed", "failures"):
        value = fields.get(key)
        if isinstance(value, str):
            values[key] = int(value)
    if "executed" not in values or "failures" not in values:
        raise ConditionError("completion record lacks executed/failures fields")
    return values
