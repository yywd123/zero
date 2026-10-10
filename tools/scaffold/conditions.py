from __future__ import annotations

import re
from pathlib import Path
from typing import Any

from structured_kv import StructuredKVError, parse_fields


class ConditionError(ValueError):
    pass


DIAGNOSTIC_EVENTS = {
    "BOOT_KERNEL_ENTER": 0x100,
    "BOOT_MEMORY_READY": 0x101,
    "BOOT_GUARDED_STACK": 0x102,
    "BOOT_ACPI_READY": 0x103,
    "BOOT_BSP_DIAGNOSTIC_READY": 0x104,
    "BOOT_RUNTIME_READY": 0x105,
    "PRODUCTION_INIT_BEGIN": 0x106,
    "PRODUCTION_READY": 0x107,
    "VTD_ACTIVATION_BEGIN": 0x200,
    "VTD_PREFLIGHT_COMPLETE": 0x201,
    "VTD_TABLES_PUBLISHED": 0x202,
    "VTD_FAULT_READY": 0x203,
    "VTD_ROOT_COMMITTED": 0x204,
    "VTD_POLL_BEGIN": 0x205,
    "VTD_POLL_COMPLETE": 0x206,
    "VTD_TRANSLATION_COMMAND": 0x207,
    "VTD_ACTIVE": 0x208,
    "VTD_FAILED": 0x209,
}

FORMATTED_MESSAGES = {
    "BOOT_MEMORY_SUMMARY": 0x100,
    "BOOT_TOPOLOGY_SUMMARY": 0x101,
    "BOOT_CACHE_SUMMARY": 0x102,
    "BOOT_PCI_SUMMARY": 0x103,
    "BOOT_ACPI_TABLE_SUMMARY": 0x104,
    "BOOT_DMAR_SUMMARY": 0x105,
    "BOOT_IOMMU_SUMMARY": 0x106,
    "BOOT_VTD_PLAN_SUMMARY": 0x107,
    "BOOT_VTD_UNIT_IDENTITY": 0x108,
    "BOOT_VTD_UNIT_CAPABILITIES": 0x109,
    "BOOT_VTD_RECEIPT_ROOT": 0x10A,
    "BOOT_VTD_RECEIPT_TRANSLATION": 0x10B,
    "BOOT_PLATFORM_SUMMARY": 0x10C,
}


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
            elif parser == "terminal-dump.v1":
                if decoded_dump is None:
                    raise ConditionError("decoded terminal dump unavailable")
                field = str(spec.get("field", ""))
                policy = str(spec["match_policy"])
                expected = spec["match_data"]
                target = decoded_dump
                if "section" in spec:
                    sections = decoded_dump.get("sections")
                    matches = [section for section in sections if isinstance(section, dict)
                               and section.get("schema") == spec["section"]] if isinstance(sections, list) else []
                    if len(matches) != 1:
                        raise ConditionError(f"decoded dump requires exactly one {spec['section']} section")
                    target = matches[0]
                observed_value = _lookup(target, field)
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
                    raise ConditionError("decoded terminal dump unavailable")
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
                # 记录匹配和数量匹配是两层策略；旧调用者保持 contains。
                record_policy = spec.get("record_match_policy", "contains")
                if record_policy not in ("contains", "exact"):
                    raise ConditionError("unsupported record_match_policy")
                count = sum(1 for line in text.splitlines() if record and (
                    line == record if record_policy == "exact" else record in line))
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
            elif parser == "diagnostic-record.v1":
                if decoded_dump is None:
                    raise ConditionError("decoded terminal dump unavailable")
                event_name = str(spec.get("event", ""))
                event = DIAGNOSTIC_EVENTS.get(event_name)
                if event is None:
                    raise ConditionError(f"unknown diagnostic event: {event_name}")
                records = _diagnostic_records(decoded_dump)
                filters = {
                    key: spec[key] for key in (
                        "status", "flags_all", "flags_none",
                        "arg0", "arg1", "arg2", "arg3",
                    ) if key in spec
                }
                matches = [record for record in records
                           if record.get("event") == event
                           and _diagnostic_record_matches(record, filters)]
                policy = str(spec["match_policy"])
                expected = spec["match_data"]
                result["observed"] = {
                    "section": "zero.dump.sidecar.v1",
                    "event": event_name,
                    "event_id": event,
                    "filters": filters,
                    "count": len(matches),
                    "sequences": [record.get("sequence") for record in matches],
                }
                result["expected"] = {"policy": policy, "data": expected}
                result["status"] = "PASS" if _matches(
                    len(matches), policy, expected) else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = (
                        "structured diagnostic record count does not satisfy match policy")
            elif parser == "message-record.v1":
                if decoded_dump is None:
                    raise ConditionError("decoded terminal dump unavailable")
                message_name = str(spec.get("message", ""))
                message = FORMATTED_MESSAGES.get(message_name)
                if message is None:
                    raise ConditionError(f"unknown formatted message: {message_name}")
                records = _message_records(decoded_dump)
                filters = {
                    key: spec[key] for key in (
                        "source_id", "flags_all", "flags_none",
                        "arg0", "arg1", "arg2", "arg3",
                    ) if key in spec
                }
                matches = [record for record in records
                           if record.get("message") == message
                           and _message_record_matches(record, filters)]
                policy = str(spec["match_policy"])
                expected = spec["match_data"]
                result["observed"] = {
                    "section": "zero.dump.messages.v1",
                    "message": message_name,
                    "message_id": message,
                    "filters": filters,
                    "count": len(matches),
                    "sequences": [record.get("sequence") for record in matches],
                }
                result["expected"] = {"policy": policy, "data": expected}
                result["status"] = "PASS" if _matches(
                    len(matches), policy, expected) else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = (
                        "formatted message record count does not satisfy match policy")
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


def _diagnostic_records(dump: dict[str, object]) -> list[dict[str, object]]:
    sections = dump.get("sections")
    if not isinstance(sections, list):
        raise ConditionError("decoded dump has no sections")
    matches = [section for section in sections
               if isinstance(section, dict)
               and section.get("schema") == "zero.dump.sidecar.v1"]
    if len(matches) != 1:
        raise ConditionError(
            "decoded dump requires exactly one zero.dump.sidecar.v1 section")
    records = matches[0].get("diagnostic_records")
    if not isinstance(records, list) or any(
            not isinstance(record, dict) for record in records):
        raise ConditionError("decoded sidecar diagnostic records are unavailable")
    return records


def _diagnostic_record_matches(
    record: dict[str, object], filters: dict[str, object],
) -> bool:
    status = filters.get("status")
    if status is not None and record.get("status") != status:
        return False
    flags = record.get("flags")
    if not isinstance(flags, int):
        return False
    flags_all = filters.get("flags_all")
    if isinstance(flags_all, int) and flags & flags_all != flags_all:
        return False
    flags_none = filters.get("flags_none")
    if isinstance(flags_none, int) and flags & flags_none:
        return False
    for key in ("arg0", "arg1", "arg2", "arg3"):
        if key not in filters:
            continue
        value = record.get(key)
        if not isinstance(value, str):
            return False
        try:
            observed = int(value, 16)
        except ValueError:
            return False
        if observed != filters[key]:
            return False
    return True


def _message_records(dump: dict[str, object]) -> list[dict[str, object]]:
    sections = dump.get("sections")
    if not isinstance(sections, list):
        raise ConditionError("decoded dump has no sections")
    matches = [section for section in sections
               if isinstance(section, dict)
               and section.get("schema") == "zero.dump.messages.v1"]
    if len(matches) != 1:
        raise ConditionError(
            "decoded dump requires exactly one zero.dump.messages.v1 section")
    records = matches[0].get("message_records")
    if not isinstance(records, list) or any(
            not isinstance(record, dict) for record in records):
        raise ConditionError("decoded formatted message records are unavailable")
    return records


def _message_record_matches(
    record: dict[str, object], filters: dict[str, object],
) -> bool:
    source = filters.get("source_id")
    if source is not None and record.get("source") != source:
        return False
    flags = record.get("flags")
    if not isinstance(flags, int):
        return False
    flags_all = filters.get("flags_all")
    if isinstance(flags_all, int) and flags & flags_all != flags_all:
        return False
    flags_none = filters.get("flags_none")
    if isinstance(flags_none, int) and flags & flags_none:
        return False
    for key in ("arg0", "arg1", "arg2", "arg3"):
        if key not in filters:
            continue
        value = record.get(key)
        if not isinstance(value, str):
            return False
        try:
            observed = int(value, 16)
        except ValueError:
            return False
        if observed != filters[key]:
            return False
    return True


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
