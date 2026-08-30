from __future__ import annotations

import hashlib
import json
import re
from collections.abc import Mapping, Sequence
from typing import NoReturn


MAX_RECORD_BYTES = 16 * 1024 * 1024
MAX_STRING_BYTES = 1024 * 1024
MAX_CONTAINER_ITEMS = 65536
MAX_SET_ITEMS = 262144
MAX_SET_JSON_BYTES = 67 * MAX_SET_ITEMS + 1
MAX_NESTING_DEPTH = 256
MIN_SIGNED_64 = -(1 << 63)
MAX_SIGNED_64 = (1 << 63) - 1
IDENTITY_RE = re.compile(r"[0-9a-f]{64}\Z")

# 由受审文档marker内容生成；运行时不得解析Markdown或接受覆盖。
SEMANTIC_CONTRACT_CONTENT_IDENTITY = "7a5929cf938ab9f62792f84973c02397b09270aecf3d35ccb532b0979c1c471a"
MANUAL_TOOL_CONTRACT_CONTENT_IDENTITY = "b849647e9110a15c2e9cbb1022d504d3b671763b6decd6d1d22a587e52cf771d"


class ContractError(ValueError):
    pass


def _fail(message: str) -> NoReturn:
    raise ContractError(message)


def _validate_string(value: str, path: str) -> None:
    try:
        encoded = value.encode("utf-8")
    except UnicodeEncodeError as error:
        raise ContractError(f"{path}: invalid Unicode scalar value") from error
    if len(encoded) > MAX_STRING_BYTES:
        _fail(f"{path}: string exceeds {MAX_STRING_BYTES} UTF-8 bytes")
    for character in value:
        codepoint = ord(character)
        if 0xD800 <= codepoint <= 0xDFFF:
            _fail(f"{path}: surrogate code point is forbidden")


def _validate_value(
        value: object,
        *,
        max_container_items: int = MAX_CONTAINER_ITEMS,
        max_depth: int = MAX_NESTING_DEPTH) -> None:
    pending: list[tuple[object, str, int]] = [(value, "$", 0)]
    while pending:
        current, path, depth = pending.pop()
        if depth > max_depth:
            _fail(f"{path}: nesting exceeds {max_depth} levels")
        if current is None or isinstance(current, bool):
            continue
        if isinstance(current, int):
            if current < MIN_SIGNED_64 or current > MAX_SIGNED_64:
                _fail(f"{path}: integer is outside signed 64-bit range")
            continue
        if isinstance(current, float):
            _fail(f"{path}: float is forbidden")
        if isinstance(current, str):
            _validate_string(current, path)
            continue
        if isinstance(current, Mapping):
            if len(current) > max_container_items:
                _fail(f"{path}: object exceeds {max_container_items} fields")
            for key, member in current.items():
                if not isinstance(key, str):
                    _fail(f"{path}: object key is not a string")
                _validate_string(key, f"{path}.<key>")
                pending.append((member, f"{path}.{key}", depth + 1))
            continue
        if isinstance(current, Sequence) and not isinstance(current, (bytes, bytearray)):
            if len(current) > max_container_items:
                _fail(f"{path}: array exceeds {max_container_items} items")
            for index in range(len(current) - 1, -1, -1):
                pending.append((current[index], f"{path}[{index}]", depth + 1))
            continue
        _fail(f"{path}: unsupported JSON value type {type(current).__name__}")


def canonical_json_bytes(
        value: object,
        *,
        max_bytes: int = MAX_RECORD_BYTES,
        max_container_items: int = MAX_CONTAINER_ITEMS,
        max_depth: int = MAX_NESTING_DEPTH) -> bytes:
    _validate_value(value, max_container_items=max_container_items, max_depth=max_depth)
    try:
        encoded = json.dumps(
            value,
            ensure_ascii=False,
            allow_nan=False,
            separators=(",", ":"),
            sort_keys=True,
        ).encode("utf-8")
    except (MemoryError, RecursionError, TypeError, UnicodeEncodeError, ValueError) as error:
        raise ContractError(f"canonical JSON encoding failed: {error}") from error
    if len(encoded) > max_bytes:
        _fail(f"canonical JSON exceeds {max_bytes} bytes")
    return encoded


def _object_pairs(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result: dict[str, object] = {}
    for key, value in pairs:
        if key in result:
            _fail(f"duplicate object key: {key}")
        result[key] = value
    return result


def _reject_constant(value: str) -> NoReturn:
    _fail(f"non-finite JSON number is forbidden: {value}")


def parse_canonical_json(
        data: bytes,
        *,
        max_bytes: int = MAX_RECORD_BYTES,
        max_container_items: int = MAX_CONTAINER_ITEMS,
        max_depth: int = MAX_NESTING_DEPTH) -> object:
    if len(data) > max_bytes:
        _fail(f"record exceeds {max_bytes} bytes")
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as error:
        raise ContractError(f"record is not UTF-8: {error}") from error
    try:
        value = json.loads(
            text,
            object_pairs_hook=_object_pairs,
            parse_constant=_reject_constant,
        )
    except ContractError:
        raise
    except (json.JSONDecodeError, MemoryError, RecursionError, ValueError) as error:
        raise ContractError(f"invalid JSON: {error}") from error
    _validate_value(value, max_container_items=max_container_items, max_depth=max_depth)
    if canonical_json_bytes(
            value,
            max_bytes=max_bytes,
            max_container_items=max_container_items,
            max_depth=max_depth) != data:
        _fail("record is not canonical JSON")
    return value


def validate_identity(value: object, *, field: str = "identity") -> str:
    if not isinstance(value, str) or IDENTITY_RE.fullmatch(value) is None:
        _fail(f"{field}: expected 64 lowercase hexadecimal characters")
    return value


def validate_closed_record(record: Mapping[str, object], expected_fields: set[str]) -> None:
    actual_fields = set(record)
    missing = sorted(expected_fields - actual_fields)
    unknown = sorted(actual_fields - expected_fields)
    if missing:
        _fail(f"missing fields: {', '.join(missing)}")
    if unknown:
        _fail(f"unknown fields: {', '.join(unknown)}")


def record_identity(record: Mapping[str, object]) -> str:
    """计算通用record hash；它不验证具体schema字段或跨record等式。"""
    schema = record.get("schema")
    if not isinstance(schema, str) or not schema:
        _fail("schema: expected non-empty string")
    _validate_string(schema, "$.schema")
    if "\0" in schema:
        _fail("schema: NUL is forbidden")
    contract_identity = validate_identity(
        record.get("contract_content_identity"),
        field="contract_content_identity",
    )
    payload = dict(record)
    payload.pop("identity", None)
    digest = hashlib.sha256()
    digest.update(b"Zero semantic experimental\0")
    digest.update(schema.encode("utf-8"))
    digest.update(b"\0")
    digest.update(contract_identity.encode("ascii"))
    digest.update(b"\0")
    digest.update(canonical_json_bytes(payload))
    return digest.hexdigest()


def verify_record_identity(record: Mapping[str, object]) -> None:
    """只验证通用record hash，不代表具体schema contract已验证。"""
    expected = validate_identity(record.get("identity"))
    actual = record_identity(record)
    if actual != expected:
        _fail(f"identity mismatch: expected {expected}, calculated {actual}")


def set_identity(tag: str, ordered_identities: Sequence[str]) -> str:
    """计算调用者已按具体contract排序后的set hash。"""
    _validate_string(tag, "$.tag")
    if not tag or "\0" in tag:
        _fail("tag: expected non-empty string without NUL")
    values = [validate_identity(value, field="set member") for value in ordered_identities]
    if len(values) > MAX_SET_ITEMS:
        _fail(f"set exceeds {MAX_SET_ITEMS} identities")
    if len(values) != len(set(values)):
        _fail("set contains duplicate identity")
    digest = hashlib.sha256()
    digest.update(b"Zero semantic set experimental\0")
    digest.update(tag.encode("utf-8"))
    digest.update(b"\0")
    digest.update(canonical_json_bytes(
        values,
        max_bytes=MAX_SET_JSON_BYTES,
        max_container_items=MAX_SET_ITEMS,
    ))
    return digest.hexdigest()
