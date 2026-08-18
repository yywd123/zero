from __future__ import annotations

import subprocess
from pathlib import Path


def resolve_panic_callers(symbol_file: Path, callers: list[dict[str, str]]) -> list[str]:
    offsets = [f"0x{caller['offset']}" for caller in callers]
    if not offsets:
        return []
    result = subprocess.run(
        ["addr2line", "-f", "-e", str(symbol_file)],
        input="\n".join(offsets), text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        timeout=5, check=False,
    )
    if result.returncode != 0:
        return [f"addr2line failed: {result.stdout.strip() or 'unknown error'}"]
    output = result.stdout.strip().splitlines()
    resolved: list[str] = []
    for index, caller in enumerate(callers):
        function = output[index * 2] if index * 2 < len(output) else "??"
        source = output[index * 2 + 1] if index * 2 + 1 < len(output) else ""
        detail = f"  [0x{caller['offset']}] {function}"
        if source and source != "??:0":
            detail += f"  ({source})"
        resolved.append(detail)
    return resolved
