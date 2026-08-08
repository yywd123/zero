#!/usr/bin/env python3
"""Validates and prints experimental Integration Test KV inputs."""

from __future__ import annotations

import hashlib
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
SHA256_PATTERN = re.compile(r"^[0-9a-f]{64}$")
PAYLOAD_ID = "ring3-smoke-flat-v1"
PAYLOAD_MAX_SIZE = 64 * 1024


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


def parse(manifest: bytes, runtime_payload: bytes) -> tuple[int, int, int, str, str, int, str]:
    if len(manifest) == 0 or len(manifest) > 64 * 1024:
        raise ValueError("manifest size is outside its supported range")
    try:
        text = manifest.decode("ascii")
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
            "profile", "iterations", "seed", "inject_mask", "payload_id",
            "payload_size", "payload_sha256",
        }:
            raise ValueError(f"manifest key is unsupported: {key}")
        values[key] = raw_value
    required = (
        "profile", "iterations", "seed", "inject_mask", "payload_id",
        "payload_size", "payload_sha256",
    )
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
    if values["payload_id"] != PAYLOAD_ID:
        raise ValueError("manifest payload ID is unsupported")
    if not DECIMAL_PATTERN.fullmatch(values["payload_size"]):
        raise ValueError("payload size is not decimal")
    payload_size = int(values["payload_size"], 10)
    if payload_size == 0 or payload_size > PAYLOAD_MAX_SIZE:
        raise ValueError("payload size is outside its supported range")
    digest = values["payload_sha256"]
    if not SHA256_PATTERN.fullmatch(digest):
        raise ValueError("payload SHA-256 is malformed")
    if len(runtime_payload) != payload_size:
        raise ValueError("runtime payload size does not match manifest")
    if hashlib.sha256(runtime_payload).hexdigest() != digest:
        raise ValueError("runtime payload SHA-256 does not match manifest")
    return iterations, seed, inject_mask, profile, values["payload_id"], payload_size, digest


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit(f"usage: {sys.argv[0]} MANIFEST PAYLOAD")
    try:
        manifest_path = Path(sys.argv[1])
        payload_path = Path(sys.argv[2])
        manifest_size = manifest_path.stat().st_size
        payload_size = payload_path.stat().st_size
        if manifest_size == 0 or manifest_size > 64 * 1024:
            raise ValueError("manifest size is outside its supported range")
        if payload_size == 0 or payload_size > PAYLOAD_MAX_SIZE:
            raise ValueError("runtime payload size is outside its supported range")
        manifest = manifest_path.read_bytes()
        runtime_payload = payload_path.read_bytes()
        if len(manifest) != manifest_size or len(runtime_payload) != payload_size:
            raise ValueError("manifest or payload changed while it was being read")
        values = parse(manifest, runtime_payload)
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error
    print(*values)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
