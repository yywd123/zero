#!/usr/bin/env python3
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
HEADERS = sorted((ROOT / "include/zero").rglob("*.h"))
CC = os.environ.get("CC", "cc")

for header in HEADERS:
    relative = header.relative_to(ROOT / "include")
    source = f"#include <{relative.as_posix()}>\nint main(void) {{ return 0; }}\n"
    result = subprocess.run(
        [CC, "-std=gnu2x", "-ffreestanding", "-fsyntax-only",
         "-I", str(ROOT / "include"), "-x", "c", "-"],
        input=source,
        text=True,
        capture_output=True,
    )
    if result.returncode != 0:
        print(f"public header gate: {relative} is not standalone", file=sys.stderr)
        print(result.stderr, file=sys.stderr)
        raise SystemExit(1)

print(f"public header gate: {len(HEADERS)} standalone headers PASS")
