#!/usr/bin/env python3
"""Writes the bounded experimental Integration Test Manifest binary."""

from __future__ import annotations

import argparse
import os
import struct
from pathlib import Path


MAGIC = 0x464D545A
VERSION = 0
HEADER = struct.Struct("<IHHIIIIII")
ALLOWED_MASK = 0x800001BF
PROFILES = {
    "active": 0,
    "active-device-only": 1,
    "endpoint-only": 2,
    "wait-operation-only": 3,
    "phase6-waitset": 4,
    "phase6-call-completion": 5,
    "device-v1-regression": 6,
}


def value(name: str, raw: str, maximum: int) -> int:
    try:
        parsed = int(raw, 0)
    except ValueError as error:
        raise SystemExit(f"{name} must be an integer: {raw}") from error
    if parsed < 0 or parsed > maximum:
        raise SystemExit(f"{name} is outside [0, {maximum}]: {raw}")
    return parsed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("output")
    parser.add_argument("iterations")
    parser.add_argument("seed")
    parser.add_argument("inject_mask")
    parser.add_argument("profile")
    arguments = parser.parse_args()
    iterations = value("iterations", arguments.iterations, 0xFFFFFFFF)
    seed = value("seed", arguments.seed, 0xFFFFFFFF)
    inject_mask = value("inject mask", arguments.inject_mask, 0xFFFFFFFF)
    try:
        profile_id = PROFILES[arguments.profile]
    except KeyError as error:
        raise SystemExit(f"unsupported integration profile: {arguments.profile}") from error
    if iterations == 0 or iterations > 100000:
        raise SystemExit("iterations must be in [1, 100000]")
    if inject_mask & ~ALLOWED_MASK:
        raise SystemExit("inject mask contains unsupported bits")
    payload = HEADER.pack(
        MAGIC, VERSION, HEADER.size, HEADER.size, iterations, seed, inject_mask,
        profile_id, 0,
    )
    output = Path(arguments.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_name(f".{output.name}.{os.getpid()}.tmp")
    temporary.write_bytes(payload)
    if output.exists() and output.read_bytes() == payload:
        temporary.unlink()
    else:
        temporary.replace(output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
