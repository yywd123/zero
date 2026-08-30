from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from contract import (
    ContractError,
    MANUAL_TOOL_CONTRACT_CONTENT_IDENTITY,
    SEMANTIC_CONTRACT_CONTENT_IDENTITY,
    canonical_json_bytes,
    parse_canonical_json,
    record_identity,
    set_identity,
)


def _read(path: Path) -> bytes:
    try:
        with path.open("rb") as stream:
            data = stream.read(16 * 1024 * 1024 + 1)
    except OSError as error:
        raise ContractError(f"cannot read {path}: {error}") from error
    if len(data) > 16 * 1024 * 1024:
        raise ContractError("input exceeds ordinary record budget")
    return data


def _write_json(value: object) -> None:
    sys.stdout.buffer.write(canonical_json_bytes(value) + b"\n")


def _mapping(value: object) -> dict[str, object]:
    if not isinstance(value, dict):
        raise ContractError("record input must be a JSON object")
    return value


def _identity_list(value: object) -> list[str]:
    if not isinstance(value, list) or not all(isinstance(item, str) for item in value):
        raise ContractError("set input must be a JSON string array")
    return value


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Non-authoritative Zero Semantic experimental hash utility")
    subcommands = parser.add_subparsers(dest="command", required=True)

    subcommands.add_parser("identities", help="print embedded contract content identities")

    calculate = subcommands.add_parser(
        "hash-record", help="hash canonical JSON without validating a concrete schema")
    calculate.add_argument("input", type=Path)

    calculate_set = subcommands.add_parser(
        "hash-ordered-set", help="hash caller-ordered identities without validating tag semantics")
    calculate_set.add_argument("tag")
    calculate_set.add_argument("input", type=Path)
    return parser


def main(argv: list[str] | None = None) -> int:
    arguments = _parser().parse_args(argv)
    try:
        if not sys.flags.isolated or not sys.flags.no_site:
            raise ContractError("CLI requires CPython isolated mode with -I -S")
        if arguments.command == "identities":
            _write_json(
                {
                    "manual_tool_contract_content_identity": MANUAL_TOOL_CONTRACT_CONTENT_IDENTITY,
                    "semantic_contract_content_identity": SEMANTIC_CONTRACT_CONTENT_IDENTITY,
                }
            )
            return 0
        value = parse_canonical_json(_read(arguments.input))
        if arguments.command == "hash-record":
            print(record_identity(_mapping(value)))
            return 0
        if arguments.command == "hash-ordered-set":
            print(set_identity(arguments.tag, _identity_list(value)))
            return 0
        raise AssertionError(f"unhandled command: {arguments.command}")
    except ContractError as error:
        print(f"semantic contract error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
