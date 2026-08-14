from __future__ import annotations

import argparse
import hashlib
import re
from pathlib import Path
from structured_kv import StructuredKVError, format_value, parse_fields


PROFILES = (
    "active", "active-device-only", "endpoint-only", "wait-operation-only",
    "phase6-waitset", "phase6-call-completion",
)
INJECTION_BITS = {
    "boundary": 1 << 0,
    "sched-prepare": 1 << 1,
    "sched-commit": 1 << 2,
    "ap-partial-start-fatal": 1 << 7,
    "fatal-stop": 1 << 31,
    "phase4-resource-child-quota": 1 << 0,
    "phase4-resource-process-quota": 1 << 1,
    "phase4-thread-stack": 1 << 2,
    "phase4-thread-revalidate": 1 << 3,
    "phase4-thread-cap-install": 1 << 4,
    "phase4-endpoint-domain": 1 << 5,
    "phase4-endpoint-owner-bind": 1 << 6,
    "phase4-endpoint-cap-install": 1 << 7,
    "phase4-wait-target-death": 1 << 8,
    "phase4-wait-revoke": 1 << 9,
}
ALLOWED_MASK = 0x800001BF
PAYLOAD_ID = "ring3-smoke-flat-v1"
PAYLOAD_MAX_SIZE = 64 * 1024
KEY_PATTERN = re.compile(r"^[A-Za-z0-9_.-]+$")
SHA256_PATTERN = re.compile(r"^[0-9a-f]{64}$")
TERMINAL_POLICIES = ("exit", "hang-on-fault")


def injection_mask(names: list[str] | tuple[str, ...]) -> int:
    mask = 0
    for name in names:
        if name not in INJECTION_BITS:
            raise ValueError(f"unsupported integration injection: {name}")
        mask |= INJECTION_BITS[name]
    if mask & ~ALLOWED_MASK:
        raise ValueError("integration injection selection contains unsupported bits")
    return mask


def _parse_number(name: str, raw: str, maximum: int) -> int:
    if raw.isdigit():
        value = int(raw, 10)
    elif re.fullmatch(r"0[xX][0-9a-fA-F]+", raw):
        value = int(raw[2:], 16)
    else:
        raise ValueError(f"{name} is not an integer")
    if value < 0 or value > maximum:
        raise ValueError(f"{name} is outside its supported range")
    return value


def write(output: Path, payload: Path, iterations: int, seed: int,
          injections: list[str] | tuple[str, ...], test_profile: str,
          terminal_policy: str = "exit") -> None:
    if test_profile not in PROFILES:
        raise ValueError(f"unsupported integration test profile: {test_profile}")
    if iterations <= 0 or iterations > 100000:
        raise ValueError("iterations is outside its supported range")
    if terminal_policy not in TERMINAL_POLICIES:
        raise ValueError("terminal policy is unsupported")
    injection_mask(injections)
    runtime_payload = payload.read_bytes()
    if not runtime_payload or len(runtime_payload) > PAYLOAD_MAX_SIZE:
        raise ValueError("runtime payload size is outside its supported range")
    text = (
        f"profile={test_profile}\n"
        f"iterations={iterations}\n"
        f"seed={seed}\n"
        f"inject={format_value(list(injections))}\n"
        f"terminal_policy={terminal_policy}\n"
        f"payload_id={PAYLOAD_ID}\n"
        f"payload_size={len(runtime_payload)}\n"
        f"payload_sha256={hashlib.sha256(runtime_payload).hexdigest()}\n"
    ).encode("ascii")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(text)


def parse(manifest: bytes, runtime_payload: bytes) -> tuple[int, int, int, str, str, str, int, str]:
    if not manifest or len(manifest) > 64 * 1024:
        raise ValueError("manifest size is outside its supported range")
    try:
        text = manifest.decode("ascii")
    except UnicodeDecodeError as error:
        raise ValueError("manifest must contain ASCII records") from error
    values: dict[str, str | list[str] | None] = {}
    for raw_line in text.split("\n"):
        line = raw_line.strip(" \t\r")
        if not line:
            continue
        try:
            fields = parse_fields(line)
        except StructuredKVError as error:
            raise ValueError("manifest record is malformed") from error
        if len(fields) != 1:
            raise ValueError("manifest record must contain one field")
        key, value = next(iter(fields.items()))
        if not KEY_PATTERN.fullmatch(key) or len(key) > 64 or len(str(value)) > 4096:
            raise ValueError("manifest key or value is outside its bounds")
        if key.startswith("cfg."):
            continue
        if key in values or key not in {"profile", "iterations", "seed", "inject", "terminal_policy", "payload_id", "payload_size", "payload_sha256"}:
            raise ValueError(f"manifest key is unsupported or duplicated: {key}")
        values[key] = value
    required = {"profile", "iterations", "seed", "inject", "terminal_policy", "payload_id", "payload_size", "payload_sha256"}
    if set(values) != required:
        raise ValueError("manifest is missing required fields")
    profile = values["profile"]
    if not isinstance(profile, str):
        raise ValueError("manifest profile must be a string")
    if profile not in PROFILES:
        raise ValueError("manifest profile is unsupported")
    terminal_policy = values["terminal_policy"]
    if not isinstance(terminal_policy, str) or terminal_policy not in TERMINAL_POLICIES:
        raise ValueError("manifest terminal policy is unsupported")
    inject = values["inject"]
    if not isinstance(inject, list):
        raise ValueError("manifest inject must be an array")
    names = inject
    if len(names) != len(set(names)) or any(not name for name in names):
        raise ValueError("manifest injection selection is malformed")
    mask = injection_mask(names)
    scalar_values = {
        key: value for key, value in values.items() if isinstance(value, str)
    }
    if len(scalar_values) != 7:
        raise ValueError("manifest scalar fields are malformed")
    iterations = _parse_number("iterations", scalar_values["iterations"], 100000)
    seed = _parse_number("seed", scalar_values["seed"], 0xFFFFFFFF)
    if iterations == 0 or scalar_values["payload_id"] != PAYLOAD_ID:
        raise ValueError("manifest runtime values are unsupported")
    if not scalar_values["payload_size"].isdigit():
        raise ValueError("payload size is not decimal")
    payload_size = int(scalar_values["payload_size"], 10)
    digest = scalar_values["payload_sha256"]
    if payload_size <= 0 or payload_size > PAYLOAD_MAX_SIZE or not SHA256_PATTERN.fullmatch(digest):
        raise ValueError("payload metadata is malformed")
    if len(runtime_payload) != payload_size or hashlib.sha256(runtime_payload).hexdigest() != digest:
        raise ValueError("runtime payload does not match manifest")
    return iterations, seed, mask, profile, terminal_policy, PAYLOAD_ID, payload_size, digest


def main() -> int:
    parser = argparse.ArgumentParser()
    subcommands = parser.add_subparsers(dest="command", required=True)
    writer = subcommands.add_parser("write")
    writer.add_argument("output")
    writer.add_argument("payload")
    writer.add_argument("iterations", type=int)
    writer.add_argument("seed", type=int)
    writer.add_argument("inject")
    writer.add_argument("profile")
    writer.add_argument("terminal_policy", nargs="?", default="exit")
    reader = subcommands.add_parser("read")
    reader.add_argument("manifest")
    reader.add_argument("payload")
    args = parser.parse_args()
    if args.command == "write":
        write(Path(args.output), Path(args.payload), args.iterations, args.seed,
              tuple(filter(None, args.inject.split(","))), args.profile,
              args.terminal_policy)
    else:
        manifest_path = Path(args.manifest)
        payload_path = Path(args.payload)
        result = parse(manifest_path.read_bytes(), payload_path.read_bytes())
        print(*result)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
