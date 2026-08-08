#!/usr/bin/env python3
"""Writes the bounded experimental Integration Test KV manifest."""

from __future__ import annotations

import argparse
import hashlib
import os
import re
from pathlib import Path


PROFILES = {
    "active": 0,
    "active-device-only": 1,
    "endpoint-only": 2,
    "wait-operation-only": 3,
    "phase6-waitset": 4,
    "phase6-call-completion": 5,
    "device-v1-regression": 6,
}
ALLOWED_MASK = 0x800001BF
DECIMAL_PATTERN = re.compile(r"^[0-9]+$")
HEX_PATTERN = re.compile(r"^0[xX][0-9a-fA-F]+$")
PAYLOAD_ID = "ring3-smoke-flat-v1"
PAYLOAD_MAX_SIZE = 64 * 1024


def value(name: str, raw: str, maximum: int) -> int:
    if HEX_PATTERN.fullmatch(raw):
        parsed = int(raw[2:], 16)
    elif DECIMAL_PATTERN.fullmatch(raw):
        parsed = int(raw, 10)
    else:
        raise SystemExit(f"{name} must be an integer: {raw}")
    if parsed < 0 or parsed > maximum:
        raise SystemExit(f"{name} is outside [0, {maximum}]: {raw}")
    return parsed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("output")
    parser.add_argument("payload")
    parser.add_argument("iterations")
    parser.add_argument("seed")
    parser.add_argument("inject_mask")
    parser.add_argument("profile")
    arguments = parser.parse_args()
    iterations = value("iterations", arguments.iterations, 100000)
    seed = value("seed", arguments.seed, 0xFFFFFFFF)
    inject_mask = value("inject mask", arguments.inject_mask, 0xFFFFFFFF)
    if iterations == 0:
        raise SystemExit("iterations must be positive")
    if inject_mask & ~ALLOWED_MASK:
        raise SystemExit("inject mask contains unsupported bits")
    if arguments.profile not in PROFILES:
        raise SystemExit(f"unsupported integration profile: {arguments.profile}")
    payload_path = Path(arguments.payload)
    try:
        payload_size = payload_path.stat().st_size
    except OSError as error:
        raise SystemExit(str(error)) from error
    if payload_size == 0 or payload_size > PAYLOAD_MAX_SIZE:
        raise SystemExit("runtime payload size is outside its supported range")
    runtime_payload = payload_path.read_bytes()
    if len(runtime_payload) != payload_size:
        raise SystemExit("runtime payload changed while it was being read")
    manifest = (
        f"profile={arguments.profile}\n"
        f"iterations={iterations}\n"
        f"seed={seed}\n"
        f"inject_mask={inject_mask}\n"
        f"payload_id={PAYLOAD_ID}\n"
        f"payload_size={len(runtime_payload)}\n"
        f"payload_sha256={hashlib.sha256(runtime_payload).hexdigest()}\n"
    ).encode("ascii")
    output = Path(arguments.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_name(f".{output.name}.{os.getpid()}.tmp")
    temporary.write_bytes(manifest)
    if output.exists() and output.read_bytes() == manifest:
        temporary.unlink()
    else:
        temporary.replace(output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
