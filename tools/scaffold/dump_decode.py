from __future__ import annotations

import argparse
import fnmatch
import json
import re
import subprocess
import sys
from pathlib import Path

from serial import _strip_prefix
from dump_schemas import DumpSchemaError, decode_section, scalar_fields, validate_sections


class DumpDecodeError(ValueError):
    pass


ENVELOPE_BEGIN = "zero.dump.envelope.v1 begin "
ENVELOPE_END = "zero.dump.envelope.v1 end"
SECTION_BEGIN = re.compile(r"^(zero\.dump\.(?:[a-z]+\.v1|root-terminal\.experimental|root-report\.experimental)) begin(?: (.*))?$")
SECTION_END = re.compile(r"^(zero\.dump\.(?:[a-z]+\.v1|root-terminal\.experimental|root-report\.experimental)) end(?: (.*))?$")

TERMINAL_CLASSIFICATIONS = {
    "termination": {"root-main-thread-exit"},
    "completion": {"test-pass", "test-fail"},
    "fatal": {"panic", "kernel-exception", "ist"},
    "diagnostic": {"nmi-snapshot"},
}


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser(
        "decode-dump", help="decode and render a terminal kernel dump"
    )
    parser.add_argument("serial", help="serial log containing a terminal dump, or '-' for stdin")
    parser.add_argument(
        "--format", choices=("human", "json"), default="human",
        help="output format (default: human)",
    )
    parser.add_argument(
        "--include", dest="includes", action="append", default=[], metavar="SCHEMA",
        help="include matching section schema (repeatable; supports '*' and '?')",
    )
    parser.add_argument(
        "--exclude", dest="excludes", action="append", default=[], metavar="SCHEMA",
        help="exclude matching section schema (repeatable; supports '*' and '?')",
    )
    parser.add_argument(
        "--symbols", type=Path, default=None, metavar="LIBZERO.SO",
        help="symbolize image-relative addresses with the specified libzero.so",
    )


def _scalar_fields(tokens: list[str]) -> dict[str, str]:
    try:
        return scalar_fields(tokens)
    except DumpSchemaError as error:
        raise DumpDecodeError(str(error)) from error


def _read_lines(data: bytes) -> list[str]:
    return [_strip_prefix(line) for line in data.decode("utf-8", errors="replace").splitlines()]


def _validate_envelope(fields: dict[str, str]) -> tuple[str, str]:
    kind = fields.get("kind")
    reason = fields.get("reason")
    if kind not in TERMINAL_CLASSIFICATIONS or reason not in TERMINAL_CLASSIFICATIONS[kind]:
        raise DumpDecodeError("terminal envelope has missing, unknown, or mismatched kind/reason")
    if kind == "termination":
        if set(fields) != {"kind", "reason", "trigger", "build_id"} \
                or fields["trigger"] != "guest" \
                or (fields["build_id"] != "unknown" and re.fullmatch(
                    r"(?:[0-9a-f]{2}){1,64}", fields["build_id"]) is None):
            raise DumpDecodeError("root terminal envelope fields are not canonical")
    elif kind in ("completion", "fatal"):
        if fields.get("trigger") != "guest" or "entry" in fields or "origin" in fields:
            raise DumpDecodeError(
                f"{kind} terminal envelope requires trigger=guest without diagnostic fields"
            )
    elif fields.get("entry") != "architectural-nmi" \
            or fields.get("origin") != "unknown" or "trigger" in fields:
        raise DumpDecodeError(
            "diagnostic terminal envelope requires entry=architectural-nmi origin=unknown"
        )
    return kind, reason


def decode_dump(data: bytes) -> dict[str, object]:
    lines = _read_lines(data)
    begins = [line for line in lines if line.startswith(ENVELOPE_BEGIN)]
    if len(begins) != 1 or lines.count(ENVELOPE_END) != 1:
        raise DumpDecodeError("expected exactly one complete terminal envelope")
    begin_index = lines.index(begins[0])
    end_index = lines.index(ENVELOPE_END)
    if end_index <= begin_index:
        raise DumpDecodeError("terminal envelope markers are out of order")

    envelope_fields = _scalar_fields(begins[0][len(ENVELOPE_BEGIN):].split())
    kind, reason = _validate_envelope(envelope_fields)
    if kind == "termination":
        # 仅新kind校验原始物理行；splitlines会吞掉VT等非法分隔符。
        raw_lines = [_strip_prefix(line.removesuffix("\r"))
                     for line in data.decode("ascii", errors="replace").split("\n")]
        raw_begin = next((i for i, line in enumerate(raw_lines)
                          if line == begins[0]), None)
        raw_end = next((i for i, line in enumerate(raw_lines)
                        if line == ENVELOPE_END), None)
        if raw_begin is None or raw_end is None or any(
                re.fullmatch(r"[!-~]+(?: [!-~]+)*", line) is None
                for line in raw_lines[raw_begin:raw_end + 1]):
            raise DumpDecodeError("root terminal requires canonical ASCII spaces")
    sections: list[dict[str, object]] = []
    envelope_records: list[str] = []
    active: dict[str, object] | None = None
    index = begin_index + 1
    while index < end_index:
        line = lines[index]
        if line.startswith(("zero.dump.boot.v1 ", "zero.dump.stop.v1 ",
                            "zero.dump.capture.v1 ")):
            if active is not None:
                raise DumpDecodeError("stop record occurs inside another section")
            tokens = line.split()
            sections.append({
                "schema": tokens[0],
                "fields": _scalar_fields(tokens[1:]),
                "records": [],
            })
            index += 1
            continue
        match = SECTION_BEGIN.match(line)
        if match:
            if match.group(1) == "zero.dump.production.v1":
                raise DumpDecodeError("deleted production primary section is not supported")
            if active is not None:
                raise DumpDecodeError("nested terminal dump sections are not valid")
            active = {
                "schema": match.group(1),
                "begin_fields": _scalar_fields((match.group(2) or "").split()),
                "records": [],
            }
            index += 1
            continue
        end_match = SECTION_END.match(line)
        if end_match:
            if active is None or active["schema"] != end_match.group(1):
                raise DumpDecodeError("terminal dump section end does not match begin")
            active["end_fields"] = _scalar_fields((end_match.group(2) or "").split())
            sections.append(active)
            active = None
            index += 1
            continue
        if active is None:
            envelope_records.append(line)
            index += 1
            continue
        records = active["records"]
        assert isinstance(records, list)
        records.append(line)
        index += 1
    if active is not None:
        raise DumpDecodeError("terminal dump section is missing its end marker")
    if not sections:
        raise DumpDecodeError("terminal envelope contains no sections")
    if kind == "termination" and envelope_records:
        raise DumpDecodeError("root terminal envelope contains undeclared records")

    for section in sections:
        try:
            decode_section(section)
        except DumpSchemaError as error:
            raise DumpDecodeError(str(error)) from error
    try:
        validate_sections(sections, kind, reason)
    except DumpSchemaError as error:
        raise DumpDecodeError(str(error)) from error
    return {
        "schema": "zero.dump.v1",
        "envelope": envelope_fields,
        "records": envelope_records,
        "sections": sections,
    }


def _display_value(value: str) -> str:
    return value


def _format_record(record: str) -> list[str]:
    tokens = record.split()
    if not tokens:
        return []
    prefix = tokens[0]
    fields = _scalar_fields(tokens[1:]) if all("=" in token for token in tokens[1:]) else {}
    if not fields:
        return [f"  {record}"]
    lines = [f"  record: {prefix}"]
    for key, value in fields.items():
        lines.append(f"    {key}: {_display_value(value)}")
    return lines


def format_dump(dump: dict[str, object]) -> str:
    lines = ["Terminal Kernel Dump", "====================", ""]
    envelope = dump["envelope"]
    assert isinstance(envelope, dict)
    lines.append("Envelope")
    for key, value in envelope.items():
        lines.append(f"  {key}: {value}")
    records = dump.get("records")
    if isinstance(records, list):
        lines.extend(f"  {record}" for record in records if record)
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
            lines.extend(f"    {line}" for line in payload.decode(
                "utf-8", errors="replace",
            ).splitlines())
        root_report = section.get("root_report")
        if isinstance(root_report, str) and root_report:
            lines.append("  root report:")
            lines.extend(f"    {line}" for line in root_report.splitlines())
        frames = section.get("frames")
        if isinstance(frames, list):
            for frame in frames:
                if not isinstance(frame, dict):
                    continue
                lines.append("  frame:")
                for key, value in frame.items():
                    lines.append(f"    {key}: {_display_value(str(value))}")
        diagnostic_records = section.get("diagnostic_records")
        if isinstance(diagnostic_records, list):
            for record in diagnostic_records:
                if not isinstance(record, dict):
                    continue
                lines.append("  diagnostic record:")
                for key, value in record.items():
                    lines.append(f"    {key}: {_display_value(str(value))}")
        message_records = section.get("message_records")
        if isinstance(message_records, list):
            for record in message_records:
                if not isinstance(record, dict):
                    continue
                lines.append("  formatted message record:")
                for key, value in record.items():
                    lines.append(f"    {key}: {_display_value(str(value))}")
        crash_records = section.get("crash_records")
        if isinstance(crash_records, list):
            for record in crash_records:
                if not isinstance(record, dict):
                    continue
                lines.append("  CPU crash record:")
                for key, value in record.items():
                    lines.append(f"    {key}: {_display_value(str(value))}")
        records = section.get("records")
        if isinstance(records, list):
            for record in records:
                if record:
                    lines.extend(_format_record(str(record)))
    return "\n".join(lines) + "\n"


def symbol_build_id(symbols: Path) -> str:
    try:
        result = subprocess.run(
            ["readelf", "-n", str(symbols)], text=True,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=5, check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise DumpDecodeError(f"could not read symbol build-id: {symbols}") from error
    match = re.search(r"Build ID:\s*([0-9a-fA-F]+)", result.stdout)
    if result.returncode != 0 or match is None:
        raise DumpDecodeError(f"symbol file has no readable GNU build-id: {symbols}")
    return match.group(1).lower()


def verify_symbol_file(dump: dict[str, object], symbols: Path) -> str:
    reason = dump.get("envelope")
    expected = reason.get("build_id") if isinstance(reason, dict) else None
    if not isinstance(expected, str) or not re.fullmatch(r"[0-9a-fA-F]+", expected):
        raise DumpDecodeError("terminal envelope has no valid build-id")
    actual = symbol_build_id(symbols)
    if actual != expected.lower():
        raise DumpDecodeError(
            f"symbol build-id mismatch: dump={expected.lower()} symbols={actual}"
        )
    return actual


def _symbol_offsets(dump: dict[str, object]) -> tuple[list[str], list[str]]:
    callers: list[str] = []
    frames: list[str] = []
    sections = dump.get("sections")
    if not isinstance(sections, list):
        return callers, frames
    for section in sections:
        if not isinstance(section, dict):
            continue
        section_frames = section.get("frames")
        if isinstance(section_frames, list):
            for frame in section_frames:
                if not isinstance(frame, dict):
                    continue
                image_offset = frame.get("image_offset")
                if isinstance(image_offset, str):
                    frames.append(f"{int(image_offset, 16):x}")
        records = section.get("records")
        if not isinstance(records, list):
            continue
        for record in records:
            text = str(record)
            caller = re.search(r"caller=\[<[0-9a-fA-F]+>\] \+0x([0-9a-fA-F]+)", text)
            frame = re.search(r"image_offset=([0-9a-fA-F]+)", text)
            if caller:
                callers.append(f"{int(caller.group(1), 16):x}")
            elif frame:
                frames.append(f"{int(frame.group(1), 16):x}")
    return callers, frames


def _resolve_symbols(
        dump: dict[str, object], symbols: Path | None,
        ) -> tuple[Path | None, dict[str, str]]:
    reason = dump.get("envelope")
    expected_build_id = reason.get("build_id") if isinstance(reason, dict) else None
    if symbols is None:
        candidates = sorted(Path("output").glob("**/libzero.so"),
            key=lambda path: str(path))
        for candidate in candidates:
            try:
                identity = subprocess.run(
                    ["readelf", "-n", str(candidate)], text=True,
                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                    timeout=5, check=False,
                ).stdout
            except (OSError, subprocess.TimeoutExpired):
                continue
            match = re.search(r"Build ID:\s*([0-9a-fA-F]+)", identity)
            if expected_build_id and match and match.group(1).lower() == expected_build_id.lower():
                symbols = candidate
                break
    if symbols is None or not symbols.is_file():
        return None, {}
    symbols = symbols.resolve()
    verify_symbol_file(dump, symbols)
    offsets: list[str] = []
    keys: list[str] = []
    seen: set[int] = set()
    callers, frames = _symbol_offsets(dump)
    for key in callers + frames:
        offset = int(key, 16)
        if offset in seen:
            continue
        seen.add(offset)
        keys.append(key)
        # Dumped callers and frame entries are return addresses. Resolve the
        # preceding byte so addr2line selects the calling instruction.
        offsets.append(f"0x{max(0, offset - 1):x}")
    if not offsets:
        return None, {}
    try:
        result = subprocess.run(
            ["addr2line", "-C", "-f", "-e", str(symbols)], input="\n".join(offsets) + "\n",
            text=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=5, check=False,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None, {}
    lines = result.stdout.splitlines()
    resolved: dict[str, str] = {}
    for index, key in enumerate(keys):
        function = lines[index * 2] if index * 2 < len(lines) else "??"
        source = lines[index * 2 + 1] if index * 2 + 1 < len(lines) else "??:0"
        resolved[key] = function if source in ("??:0", "??") else f"{function} ({source})"
    return symbols, resolved


def format_symbols(dump: dict[str, object], symbols: Path,
        resolved: dict[str, str]) -> str:
    callers, frames = _symbol_offsets(dump)
    lines = [f"Symbols from {symbols}", "=" * 40]
    if callers:
        lines.append("Caller:")
        lines.extend(f"  +0x{offset}: {resolved[offset]}"
            for offset in dict.fromkeys(callers) if offset in resolved)
    if frames:
        if callers:
            lines.append("")
        lines.append("Stacktrace (most recent call last):")
        lines.extend(f"  +0x{offset}: {resolved[offset]}"
            for offset in dict.fromkeys(frames) if offset in resolved)
    return "\n".join(lines) + "\n"


def _json_dump(value: object) -> object:
    if isinstance(value, bytes):
        return {
            "encoding": "bytes",
            "hex": value.hex(),
            "text": value.decode("utf-8", errors="replace"),
        }
    if isinstance(value, dict):
        return {key: _json_dump(item) for key, item in value.items()}
    if isinstance(value, list):
        return [_json_dump(item) for item in value]
    return value


def dump_json_value(dump: dict[str, object]) -> dict[str, object]:
    value = _json_dump(dump)
    assert isinstance(value, dict)
    stacktrace: list[dict[str, object]] = []
    sections = value.get("sections")
    symbols = value.get("symbols")
    if isinstance(sections, list):
        for section in sections:
            if not isinstance(section, dict) or section.get("schema") != "zero.dump.stack.v1":
                continue
            frames = section.pop("frames", [])
            if not isinstance(frames, list):
                continue
            for frame in frames:
                if not isinstance(frame, dict):
                    continue
                image_offset = frame.get("image_offset")
                if isinstance(image_offset, str) and isinstance(symbols, dict):
                    symbol = symbols.get(f"{int(image_offset, 16):x}")
                    if isinstance(symbol, str):
                        frame["symbol"] = symbol
                stacktrace.append(frame)
    value["stacktrace"] = stacktrace
    return value


def filter_dump(dump: dict[str, object], includes: list[str], excludes: list[str]) -> dict[str, object]:
    sections = dump.get("sections")
    if not isinstance(sections, list):
        raise DumpDecodeError("terminal dump sections are malformed")

    def matches(schema: object, patterns: list[str]) -> bool:
        return isinstance(schema, str) and any(fnmatch.fnmatchcase(schema, pattern) for pattern in patterns)

    selected = [section for section in sections
        if isinstance(section, dict)
        and (not includes or matches(section.get("schema"), includes))
        and not matches(section.get("schema"), excludes)]
    filtered = dict(dump)
    filtered["sections"] = selected
    return filtered


def run(argument: argparse.Namespace) -> int:
    try:
        data = sys.stdin.buffer.read() if argument.serial == "-" \
            else Path(argument.serial).read_bytes()
        dump = decode_dump(data)
        dump = filter_dump(dump, argument.includes, argument.excludes)
        symbols_file, resolved = _resolve_symbols(dump, argument.symbols)
        if resolved:
            dump = dict(dump)
            dump["symbols_file"] = str(symbols_file)
            dump["symbols"] = resolved
    except (OSError, DumpDecodeError) as error:
        print(f"decode-dump: {error}", file=sys.stderr)
        return 1
    if argument.format == "json":
        print(json.dumps(dump_json_value(dump), indent=2, sort_keys=True))
    else:
        output = format_dump(dump)
        if resolved:
            assert symbols_file is not None
            output += "\n" + format_symbols(dump, symbols_file, resolved)
        sys.stdout.write(output)
    return 0
