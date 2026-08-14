from __future__ import annotations

from typing import TypeAlias


class StructuredKVError(ValueError):
    pass


StructuredValue: TypeAlias = str | list[str] | None


def parse_fields(text: str) -> dict[str, StructuredValue]:
    fields: dict[str, StructuredValue] = {}
    index = 0
    length = len(text)
    while index < length:
        while index < length and text[index].isspace():
            index += 1
        if index == length:
            break
        key_start = index
        while index < length and not text[index].isspace() and text[index] != "=":
            index += 1
        key = text[key_start:index]
        if not key or index >= length or text[index] != "=":
            raise StructuredKVError("record contains malformed fields")
        if key in fields:
            raise StructuredKVError(f"duplicate field: {key}")
        index += 1
        value, index = _parse_value(text, index)
        fields[key] = value
    return fields


def _parse_value(text: str, index: int) -> tuple[StructuredValue, int]:
    if index >= len(text):
        raise StructuredKVError("empty value is not allowed")
    if text.startswith("(null)", index):
        end = index + len("(null)")
        if end < len(text) and not text[end].isspace():
            raise StructuredKVError("special value must be delimited")
        return None, end
    if text[index] == '"':
        return _parse_quoted(text, index)
    if text[index] == "[":
        return _parse_array(text, index)
    start = index
    while index < len(text) and not text[index].isspace():
        if text[index] in ',[]"':
            raise StructuredKVError("reserved character must be quoted")
        index += 1
    if start == index:
        raise StructuredKVError("empty value is not allowed")
    return text[start:index], index


def _parse_quoted(text: str, index: int) -> tuple[str, int]:
    index += 1
    result: list[str] = []
    while index < len(text):
        character = text[index]
        index += 1
        if character == '"':
            return "".join(result), index
        if character != "\\":
            result.append(character)
            continue
        if index >= len(text):
            break
        escaped = text[index]
        index += 1
        escapes = {"\\": "\\", '"': '"', "n": "\n", "r": "\r", "t": "\t"}
        if escaped in escapes:
            result.append(escapes[escaped])
            continue
        raise StructuredKVError("unsupported string escape")
    raise StructuredKVError("unterminated quoted value")


def _parse_array(text: str, index: int) -> tuple[list[str], int]:
    index += 1
    values: list[str] = []
    while True:
        while index < len(text) and text[index].isspace():
            index += 1
        if index >= len(text):
            raise StructuredKVError("unterminated array")
        if text[index] == "]":
            return values, index + 1
        if text[index] == '"':
            value, index = _parse_quoted(text, index)
        else:
            start = index
            while index < len(text) and text[index] not in ",] \t\r\n":
                if text[index] in "[()":
                    raise StructuredKVError("invalid array element")
                index += 1
            if start == index:
                raise StructuredKVError("empty array element")
            value = text[start:index]
        values.append(value)
        while index < len(text) and text[index].isspace():
            index += 1
        if index >= len(text) or text[index] not in ",]":
            raise StructuredKVError("array elements must be comma-separated")
        if text[index] == "]":
            return values, index + 1
        index += 1
        if index < len(text) and text[index] == "]":
            raise StructuredKVError("trailing array comma")


def format_value(value: StructuredValue) -> str:
    if value is None:
        return "(null)"
    if isinstance(value, list):
        return "[" + ",".join(_format_string(item) for item in value) + "]"
    return _format_string(value)


def _format_string(value: str) -> str:
    if value and value != "(null)" and all(
            not character.isspace() and character not in ',[]"' for character in value):
        return value
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    escaped = escaped.replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t")
    return f'"{escaped}"'


def format_fields(fields: dict[str, StructuredValue]) -> str:
    return " ".join(f"{key}={format_value(value)}" for key, value in fields.items())
