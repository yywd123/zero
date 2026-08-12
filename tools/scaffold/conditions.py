from __future__ import annotations

import re
from pathlib import Path


class ConditionError(ValueError):
    pass


def evaluate(
    conditions: object,
    *,
    log_path: Path,
    run_spec: dict[str, object] | None,
    receipt_path: Path | None = None,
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
        assertion = str(spec["assert"])
        required = bool(spec.get("required", True))
        result: dict[str, object] = {
            "condition_id": condition_id,
            "status": "ERROR",
            "source": source,
            "parser": parser,
            "assertion": assertion,
            "required": required,
            "observed": {},
            "expected": assertion,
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
                result["status"] = "PASS" if observed["executed"] == observed["discovered"] and observed["failed"] == 0 else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = "executed test count or failure count does not match catalog"
            elif parser == "text-records.v1":
                record = str(spec.get("record", ""))
                count = sum(1 for line in log.splitlines() if record and record in line)
                result["observed"] = {"record": record, "count": count}
                result["status"] = "PASS" if assertion == "count == 1" and count == 1 else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = "record count does not satisfy assertion"
            elif parser == "file-identity.v1":
                receipt = receipt_path.read_text(encoding="utf-8", errors="replace") if receipt_path and receipt_path.is_file() else log
                source = _field(receipt, "payload_source_sha256")
                observed = _field(receipt, "payload_sha256")
                result["observed"] = {"declared_sha256": source, "observed_sha256": observed}
                result["status"] = "PASS" if source and source == observed else "FAIL"
                if result["status"] == "FAIL":
                    result["failure_reason"] = "payload identity is missing or mismatched"
            else:
                raise ConditionError(f"unsupported parser: {parser}")
        except (KeyError, ValueError, ConditionError) as error:
            result["status"] = "ERROR"
            result["failure_reason"] = str(error)
        results.append(result)
    return results


def _field(text: str, key: str) -> str | None:
    match = re.search(rf"(?:^|\s){re.escape(key)}=([^\s]+)", text)
    return match.group(1) if match else None


def _completion_fields(text: str) -> dict[str, int]:
    lines = [line for line in text.splitlines() if "test: complete " in line]
    if len(lines) != 1:
        raise ConditionError("requires exactly one completion record")
    values: dict[str, int] = {}
    for token in lines[0].split():
        key, separator, value = token.partition("=")
        if separator and key in {"executed", "failures"}:
            values[key] = int(value)
    if "executed" not in values or "failures" not in values:
        raise ConditionError("completion record lacks executed/failures fields")
    return values
