#!/usr/bin/env python3
"""Resolves Zero kernel stack traces against libzero.so via addr2line.

Usage:
    python tool.py path/to/libzero.so < stacktrace.txt
    echo "[<ffff800006366f1b>] +0x1ff1b" | python tool.py path/to/libzero.so

Input format (from kernel panic/intr_handler output):
    [<ffff800006366f1b>] +0x1ff1b
"""

import subprocess
import sys
import os
import re

PATTERN = re.compile(r'\[\<[0-9a-fA-F]+\>\]\s+\+0x([0-9a-fA-F]+)')


def resolve_batch(libzero_path, offsets):
    """Call addr2line once with all offsets, returning a list of 'func (src)'."""
    if not offsets:
        return []
    result = subprocess.run(
        ['addr2line', '-f', '-e', libzero_path],
        input='\n'.join(offsets),
        capture_output=True, text=True,
    )
    if result.returncode != 0:
        sys.stderr.write(f"addr2line failed: {result.stderr.strip()}\n")
        return ['??'] * len(offsets)

    lines = result.stdout.strip().split('\n')
    resolved = []
    for i in range(0, len(lines), 2):
        func = lines[i] if i < len(lines) else '??'
        src = lines[i + 1] if i + 1 < len(lines) and lines[i + 1] != '??:0' else ''
        if src and src != '??:0':
            resolved.append(f"{func}  ({src})")
        else:
            resolved.append(func)
    return resolved


def main():
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <path_to_libzero.so>", file=sys.stderr)
        sys.exit(1)

    libzero_path = sys.argv[1]
    if not os.path.isfile(libzero_path):
        print(f"Error: {libzero_path} not found", file=sys.stderr)
        sys.exit(1)

    lines = [ln.strip() for ln in sys.stdin]
    offsets = []
    raw_lines = []

    for line in lines:
        m = PATTERN.search(line)
        if m:
            offsets.append('0x' + m.group(1))
            raw_lines.append(line)
        elif line:
            offsets.append(None)
            raw_lines.append(line)

    resolved = resolve_batch(libzero_path, [o for o in offsets if o is not None])

    r_idx = 0
    for i, raw in enumerate(raw_lines):
        m = PATTERN.search(raw)
        if m:
            offset = '0x' + m.group(1)
            sym = resolved[r_idx] if r_idx < len(resolved) else '??'
            r_idx += 1
            print(f"  [{offset}] {sym}")
        else:
            print(f"  {raw}")


if __name__ == '__main__':
    main()
