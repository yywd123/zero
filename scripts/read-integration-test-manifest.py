#!/usr/bin/env python3
"""Validates and prints experimental Integration Test Manifest runtime inputs."""

from __future__ import annotations

import struct
import sys
from pathlib import Path


MAGIC = 0x464D545A
VERSION = 0
HEADER = struct.Struct("<IHHIIIIII")
ALLOWED_MASK = 0x800001BF
MAX_ITERATIONS = 100000
PROFILES = (
    "active",
    "active-device-only",
    "endpoint-only",
    "wait-operation-only",
    "phase6-waitset",
    "phase6-call-completion",
    "device-v1-regression",
)


def parse(payload: bytes) -> tuple[int, int, int, str]:
    if len(payload) != HEADER.size:
        raise ValueError("manifest must be exactly 32 bytes")
    fields = HEADER.unpack(payload)
    magic, version, header_size, total_size = fields[:4]
    iterations, seed, inject_mask, profile_id, reserved = fields[4:]
    if magic != MAGIC or version != VERSION or header_size != HEADER.size \
            or total_size != HEADER.size or reserved != 0:
        raise ValueError("manifest header is invalid")
    if iterations == 0 or iterations > MAX_ITERATIONS:
        raise ValueError("manifest iterations are outside the supported range")
    if inject_mask & ~ALLOWED_MASK:
        raise ValueError("manifest injection mask contains unsupported bits")
    if profile_id >= len(PROFILES):
        raise ValueError("manifest profile is unsupported")
    return iterations, seed, inject_mask, PROFILES[profile_id]


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit(f"usage: {sys.argv[0]} MANIFEST")
    try:
        values = parse(Path(sys.argv[1]).read_bytes())
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error
    print(*values)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
