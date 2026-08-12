from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

from serial import _strip_prefix


class LogDecodeError(ValueError):
    pass


ENVELOPE_BEGIN = "zero.fatal.envelope.v1 begin "
ENVELOPE_END = "zero.fatal.envelope.v1 end"
SECTION_BEGIN = re.compile(r"^(zero\.fatal\.[a-z]+\.v1) begin(?: (.*))?$")
SECTION_END = re.compile(r"^(zero\.fatal\.[a-z]+\.v1) end(?: (.*))?$")
HEX_VALUE = re.compile(r"^[0-9a-f]{16}$")


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser(
        "decode-log", help="decode and pretty-print a fatal kernel dump"
    )
    parser.add_argument("serial", type=Path, help="serial log containing a fatal dump")
    parser.add_argument(
        "--format", choices=("pretty", "json"), default="pretty",
        help="output format (default: pretty)",
    )
    parser.add_argument(
        "--raw", action="store_true",
        help="write decoded kernel ring bytes instead of the complete dump",
    )


def _fields(tokens: list[str]) -> dict[str, str]:
    fields: dict[str, str] = {}
    for token in tokens:
        key, separator, value = token.partition("=")
        if not separator or not key or not value or key in fields:
            raise LogDecodeError("record contains malformed or duplicate fields")
        fields[key] = value
    return fields


def _parse_hex(value: str) -> int | None:
    if not HEX_VALUE.fullmatch(value):
        return None
    return int(value, 16)


def _read_lines(data: bytes) -> list[str]:
    return [_strip_prefix(line) for line in data.decode("utf-8", errors="replace").splitlines()]


def decode_dump(data: bytes) -> dict[str, object]:
    lines = _read_lines(data)
    begins = [line for line in lines if line.startswith(ENVELOPE_BEGIN)]
    if len(begins) != 1 or lines.count(ENVELOPE_END) != 1:
        raise LogDecodeError("expected exactly one complete fatal envelope")
    begin_index = lines.index(begins[0])
    end_index = lines.index(ENVELOPE_END)
    if end_index <= begin_index:
        raise LogDecodeError("fatal envelope markers are out of order")

    reason_fields = _fields(begins[0][len(ENVELOPE_BEGIN):].split())
    sections: list[dict[str, object]] = []
    active: dict[str, object] | None = None
    index = begin_index + 1
    while index < end_index:
        line = lines[index]
        if line.startswith("zero.fatal.stop.v1 "):
            if active is not None:
                raise LogDecodeError("stop record occurs inside another section")
            tokens = line.split()
            sections.append({
                "schema": "zero.fatal.stop.v1",
                "fields": _fields(tokens[1:]),
                "records": [],
            })
            index += 1
            continue
        match = SECTION_BEGIN.match(line)
        if match:
            if active is not None:
                raise LogDecodeError("nested fatal dump sections are not valid")
            active = {
                "schema": match.group(1),
                "begin_fields": _fields((match.group(2) or "").split()),
                "records": [],
            }
            index += 1
            continue
        end_match = SECTION_END.match(line)
        if end_match:
            if active is None or active["schema"] != end_match.group(1):
                raise LogDecodeError("fatal dump section end does not match begin")
            active["end_fields"] = _fields((end_match.group(2) or "").split())
            sections.append(active)
            active = None
            index += 1
            continue
        if active is None:
            raise LogDecodeError(f"unexpected line in fatal envelope: {line}")
        records = active["records"]
        assert isinstance(records, list)
        records.append(line)
        index += 1
    if active is not None:
        raise LogDecodeError("fatal dump section is missing its end marker")
    if not sections:
        raise LogDecodeError("fatal envelope contains no sections")

    for section in sections:
        if section["schema"] != "zero.fatal.ring.v1":
            continue
        records = section["records"]
        assert isinstance(records, list)
        metadata = section["begin_fields"]
        assert isinstance(metadata, dict)
        if set(metadata) != {
            "status", "encoding", "commit_sequence", "total_bytes", "rotations",
            "available_bytes", "copied_bytes",
        } or metadata["encoding"] != "hex":
            raise LogDecodeError("ring metadata does not match ring.v1")
        payload_text = "".join(records)
        if any(character not in "0123456789abcdef" for character in payload_text):
            raise LogDecodeError("ring payload contains non-hex data")
        try:
            payload = bytes.fromhex(payload_text)
            copied_bytes = int(str(metadata["copied_bytes"]), 16)
        except ValueError as error:
            raise LogDecodeError("ring payload or copied_bytes is malformed") from error
        if len(payload) != copied_bytes:
            raise LogDecodeError("ring payload length does not match copied_bytes")
        section["payload_hex"] = payload_text
        section["payload"] = payload
        section["records"] = []
    return {"schema": "zero.fatal.dump.v1", "reason": reason_fields, "sections": sections}


def _display_value(value: str) -> str:
    parsed = _parse_hex(value)
    return f"{value} ({parsed:#x})" if parsed is not None else value


def _format_record(record: str) -> list[str]:
    tokens = record.split()
    if not tokens:
        return []
    prefix = tokens[0]
    fields = _fields(tokens[1:]) if all("=" in token for token in tokens[1:]) else {}
    if not fields:
        return [f"  {record}"]
    lines = [f"  record: {prefix}"]
    for key, value in fields.items():
        lines.append(f"    {key}: {_display_value(value)}")
    return lines


def format_dump(dump: dict[str, object]) -> str:
    lines = ["Fatal Kernel Dump", "=================", ""]
    reason = dump["reason"]
    assert isinstance(reason, dict)
    lines.append("Envelope")
    for key, value in reason.items():
        lines.append(f"  {key}: {value}")
    sections = dump["sections"]
    assert isinstance(sections, list)
    for section in sections:
        schema = str(section["schema"])
        lines.extend(["", schema])
        for field_name in ("begin_fields", "fields", "end_fields"):
            fields = section.get(field_name)
            if not isinstance(fields, dict):
                continue
            for key, value in fields.items():
                lines.append(f"  {key}: {_display_value(str(value))}")
        payload = section.get("payload")
        if isinstance(payload, bytes):
            lines.append("  decoded ring:")
            text = payload.decode("utf-8", errors="replace")
            lines.extend(f"    {line}" for line in text.splitlines())
        records = section.get("records")
        if isinstance(records, list):
            for record in records:
                if record:
                    lines.extend(_format_record(str(record)))
    return "\n".join(lines) + "\n"


def _json_dump(value: object) -> object:
    if isinstance(value, bytes):
        return value.decode("utf-8", errors="replace")
    if isinstance(value, dict):
        return {key: _json_dump(item) for key, item in value.items() if key != "payload"}
    if isinstance(value, list):
        return [_json_dump(item) for item in value]
    return value


def dump_json_value(dump: dict[str, object]) -> dict[str, object]:
    value = _json_dump(dump)
    assert isinstance(value, dict)
    return value


def run(argument: argparse.Namespace) -> int:
    try:
        dump = decode_dump(argument.serial.read_bytes())
    except (OSError, LogDecodeError) as error:
        print(f"decode-log: {error}", file=sys.stderr)
        return 1
    if argument.raw:
        ring = next((section for section in dump["sections"]
            if section["schema"] == "zero.fatal.ring.v1"), None)
        if not ring or not isinstance(ring.get("payload"), bytes):
            print("decode-log: dump has no decodable kernel ring", file=sys.stderr)
            return 1
        sys.stdout.buffer.write(ring["payload"])
    elif argument.format == "json":
        print(json.dumps(dump_json_value(dump), indent=2, sort_keys=True))
    else:
        sys.stdout.write(format_dump(dump))
    return 0
