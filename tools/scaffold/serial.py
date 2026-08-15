from __future__ import annotations

import re
from pathlib import Path


PANIC_CALLER = re.compile(r"caller=\[<(?P<address>[0-9a-fA-F]+)>\] \+0x(?P<offset>[0-9a-fA-F]+)")
FATAL_RIP = re.compile(r"\brip=(?:0x)?(?P<rip>[0-9a-fA-F]+)")
COMPLETE = re.compile(r"^test: complete .*")


def parse_serial(path: Path) -> dict[str, object]:
    data = path.read_bytes() if path.is_file() else b""
    return parse_bytes(data)


def parse_bytes(data: bytes) -> dict[str, object]:
    raw_lines = data.splitlines(keepends=True)
    lines = [
        raw_line.rstrip(b"\r\n").decode("utf-8", errors="replace")
        for raw_line in raw_lines
    ]
    findings: list[dict[str, object]] = []
    completion = [line for line in lines if COMPLETE.match(_strip_prefix(line))]
    panic_callers = []
    fatal_rips = []
    byte_offset = 0
    for index, line in enumerate(lines):
        clean = _strip_prefix(line)
        if "panic:" in clean or "caller=[<" in clean:
            finding: dict[str, object] = {
                "kind": "kernel-panic", "line": index + 1,
                "serial_offset": byte_offset, "source": "serial", "text": clean,
            }
            match = PANIC_CALLER.search(clean)
            if match:
                caller = {key: value.lower() for key, value in match.groupdict().items()}
                finding["caller"] = caller
                panic_callers.append(caller)
            findings.append(finding)
        if "fatal" in clean.lower() or "rip=" in clean:
            match = FATAL_RIP.search(clean)
            if match:
                rip = match.group("rip").lower()
                fatal_rips.append(rip)
                findings.append({
                    "kind": "fatal-rip", "line": index + 1,
                    "serial_offset": byte_offset, "source": "serial", "rip": rip, "text": clean,
                })
        if "[FAIL]" in clean:
            findings.append({
                "kind": "test-failure", "line": index + 1,
                "serial_offset": byte_offset, "source": "serial", "text": clean,
            })
        if "[SKIP]" in clean:
            findings.append({
                "kind": "test-skip", "line": index + 1,
                "serial_offset": byte_offset, "source": "serial", "text": clean,
            })
        byte_offset += len(raw_lines[index])
    return {
        "bytes": len(data),
        "lines": len(lines),
        "completion_count": len(completion),
        "completion": completion[-1] if completion else None,
        "panic_callers": panic_callers,
        "fatal_rips": fatal_rips,
        "findings": findings,
        "terminal_count": len(completion),
        "tail_complete": bool(data) and data.endswith((b"\n", b"\r")),
    }


class SerialParser:
    def __init__(self) -> None:
        self._data = bytearray()

    def feed(self, chunk: bytes) -> None:
        self._data.extend(chunk)

    def finish(self) -> dict[str, object]:
        return parse_bytes(bytes(self._data))


def _strip_prefix(line: str) -> str:
    return re.sub(r"^\[ *[0-9]+\.[0-9]+\] ", "", line)


def classify_debug_exit(status: int) -> str:
    return {1: "PASS", 3: "FAIL", 7: "PANIC",
            9: "UART_POLL_EXHAUSTED"}.get(status, "UNKNOWN")
