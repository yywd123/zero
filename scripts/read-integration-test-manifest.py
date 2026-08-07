#!/usr/bin/env python3
"""Validates and prints experimental Integration Test KV inputs."""

from __future__ import annotations

import re
import sys
from pathlib import Path


PROFILES = (
    "active",
    "active-device-only",
    "endpoint-only",
    "wait-operation-only",
    "phase6-waitset",
    "phase6-call-completion",
    "device-v1-regression",
)
ALLOWED_MASK = 0x800001BF
KEY_PATTERN = re.compile(r"^[A-Za-z0-9_.-]+$")
DECIMAL_PATTERN = re.compile(r"^[0-9]+$")
HEX_PATTERN = re.compile(r"^0[xX][0-9a-fA-F]+$")


def parse_number(name: str, raw: str, maximum: int) -> int:
    if HEX_PATTERN.fullmatch(raw):
        value = int(raw[2:], 16)
    elif DECIMAL_PATTERN.fullmatch(raw):
        value = int(raw, 10)
    else:
        raise ValueError(f"{name} is not an integer")
    if value < 0 or value > maximum:
        raise ValueError(f"{name} is outside its supported range")
    return value


def parse(payload: bytes) -> tuple[int, int, int, str]:
    if len(payload) == 0 or len(payload) > 64 * 1024:
        raise ValueError("manifest size is outside its supported range")
    try:
        text = payload.decode("ascii")
    except UnicodeDecodeError as error:
        raise ValueError("manifest must contain ASCII records") from error
    values: dict[str, str] = {}
    for raw_line in text.split("\n"):
        line = raw_line.strip(" \t\r")
        if not line:
            continue
        if "=" not in line:
            raise ValueError("manifest record is malformed")
        key, raw_value = line.split("=", 1)
        raw_value = raw_value.strip(" \t\r")
        if not KEY_PATTERN.fullmatch(key) or len(key) > 64 or len(raw_value) > 4096:
            raise ValueError("manifest key or value is outside its bounds")
        if key.startswith("cfg."):
            continue
        if key in values:
            raise ValueError(f"manifest key is duplicated: {key}")
        if key not in {
            "profile", "iterations", "seed", "inject_mask",
        }:
            raise ValueError(f"manifest key is unsupported: {key}")
        values[key] = raw_value
    required = ("profile", "iterations", "seed", "inject_mask")
    if any(key not in values for key in required):
        raise ValueError("manifest is missing required fields")
    profile = values["profile"]
    if profile not in PROFILES:
        raise ValueError("manifest profile is unsupported")
    iterations = parse_number("iterations", values["iterations"], 100000)
    seed = parse_number("seed", values["seed"], 0xFFFFFFFF)
    inject_mask = parse_number("inject mask", values["inject_mask"], 0xFFFFFFFF)
    if iterations == 0 or inject_mask & ~ALLOWED_MASK:
        raise ValueError("manifest runtime values are unsupported")
    return iterations, seed, inject_mask, profile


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
