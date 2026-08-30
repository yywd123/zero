from __future__ import annotations

import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


SEMANTIC_DIR = Path(__file__).resolve().parents[1]
REPOSITORY_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(SEMANTIC_DIR))

from contract import (  # noqa: E402
    ContractError,
    MANUAL_TOOL_CONTRACT_CONTENT_IDENTITY,
    SEMANTIC_CONTRACT_CONTENT_IDENTITY,
    canonical_json_bytes,
    parse_canonical_json,
    record_identity,
    set_identity,
    verify_record_identity,
)


def _marker_hash(path: Path, begin: bytes, end: bytes, prefix: bytes) -> str:
    content = path.read_bytes()
    begin_offset = content.index(begin) + len(begin)
    end_offset = content.index(end, begin_offset)
    return hashlib.sha256(prefix + content[begin_offset:end_offset]).hexdigest()


class ContractTests(unittest.TestCase):
    def test_embedded_contract_identities_match_reviewed_markers(self) -> None:
        semantic = _marker_hash(
            REPOSITORY_ROOT / "doc/engineering/static-semantic-analysis.md",
            b"<!-- ZERO_SEMANTIC_EXPERIMENTAL_CONTRACT_BEGIN -->",
            b"<!-- ZERO_SEMANTIC_EXPERIMENTAL_CONTRACT_END -->",
            b"Zero semantic contract experimental\0",
        )
        manual = _marker_hash(
            REPOSITORY_ROOT / "doc/engineering/scaffold-tool-environment.md",
            b"<!-- ZERO_MANUAL_SEMANTIC_TOOL_CONTRACT_BEGIN -->",
            b"<!-- ZERO_MANUAL_SEMANTIC_TOOL_CONTRACT_END -->",
            b"Zero manual semantic tool contract experimental\0",
        )
        self.assertEqual(semantic, SEMANTIC_CONTRACT_CONTENT_IDENTITY)
        self.assertEqual(manual, MANUAL_TOOL_CONTRACT_CONTENT_IDENTITY)

    def test_canonical_json_has_sorted_utf8_keys_without_newline(self) -> None:
        self.assertEqual(canonical_json_bytes({"z": 1, "a": "值"}), b'{"a":"\xe5\x80\xbc","z":1}')
        self.assertEqual(canonical_json_bytes({"中": 1, "é": 2}), '{"é":2,"中":1}'.encode())

    def test_parser_rejects_noncanonical_and_duplicate_records(self) -> None:
        with self.assertRaisesRegex(ContractError, "not canonical"):
            parse_canonical_json(b'{"b": 1, "a": 2}')
        with self.assertRaisesRegex(ContractError, "duplicate object key"):
            parse_canonical_json(b'{"a":1,"a":2}')
        with self.assertRaisesRegex(ContractError, "duplicate object key"):
            parse_canonical_json(b'{"a":1,"\\u0061":2}')
        with self.assertRaisesRegex(ContractError, "not canonical"):
            parse_canonical_json(b'{"a":-0}')

    def test_encoder_rejects_float_wide_integer_and_surrogate(self) -> None:
        for value in (1.0, 1 << 63, "\ud800"):
            with self.subTest(value=repr(value)):
                with self.assertRaises(ContractError):
                    canonical_json_bytes(value)

    def test_record_identity_and_verification(self) -> None:
        record: dict[str, object] = {
            "contract_content_identity": "1" * 64,
            "identity": "0" * 64,
            "schema": "zero.semantic.fixture.experimental",
            "value": 7,
        }
        payload = dict(record)
        payload.pop("identity")
        expected = hashlib.sha256(
            b"Zero semantic experimental\0"
            + b"zero.semantic.fixture.experimental\0"
            + b"1" * 64
            + b"\0"
            + canonical_json_bytes(payload)
        ).hexdigest()
        self.assertEqual(record_identity(record), expected)
        record["identity"] = expected
        verify_record_identity(record)
        record["value"] = 8
        with self.assertRaisesRegex(ContractError, "identity mismatch"):
            verify_record_identity(record)

    def test_set_identity_preserves_order_and_rejects_duplicates(self) -> None:
        first = "1" * 64
        second = "2" * 64
        tag = "zero.semantic.fixture-set.experimental"
        expected = hashlib.sha256(
            b"Zero semantic set experimental\0"
            + tag.encode()
            + b"\0"
            + canonical_json_bytes([first, second])
        ).hexdigest()
        self.assertEqual(set_identity(tag, [first, second]), expected)
        self.assertNotEqual(set_identity(tag, [second, first]), expected)
        with self.assertRaisesRegex(ContractError, "duplicate"):
            set_identity(tag, [first, first])

    def test_parser_rejects_trailing_newline(self) -> None:
        with self.assertRaisesRegex(ContractError, "not canonical"):
            parse_canonical_json(json.dumps({"a": 1}).encode() + b"\n")

    def test_parser_number_boundaries(self) -> None:
        self.assertEqual(parse_canonical_json(b"-9223372036854775808"), -(1 << 63))
        self.assertEqual(parse_canonical_json(b"9223372036854775807"), (1 << 63) - 1)
        for data in (
                b"-9223372036854775809", b"9223372036854775808", b"01", b"1.0",
                b"1e0", b"NaN", b"Infinity", b"-Infinity"):
            with self.subTest(data=data):
                with self.assertRaises(ContractError):
                    parse_canonical_json(data)

    def test_value_capacity_and_depth_are_bounded(self) -> None:
        with self.assertRaisesRegex(ContractError, "string exceeds"):
            canonical_json_bytes("x" * (1024 * 1024 + 1))
        with self.assertRaisesRegex(ContractError, "array exceeds"):
            canonical_json_bytes([None] * 65537)
        value: object = None
        for _ in range(257):
            value = [value]
        with self.assertRaisesRegex(ContractError, "nesting exceeds"):
            canonical_json_bytes(value)

    def test_cli_requires_isolated_no_site_mode(self) -> None:
        cli = SEMANTIC_DIR / "contract_cli.py"
        rejected = subprocess.run(
            [sys.executable, str(cli), "identities"],
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        self.assertEqual(rejected.returncode, 2)
        self.assertIn("requires CPython isolated mode", rejected.stderr)
        accepted = subprocess.run(
            [sys.executable, "-I", "-B", "-S", str(cli), "identities"],
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        self.assertEqual(accepted.returncode, 0, accepted.stderr)

    def test_cli_rejects_oversized_input_before_json_parse(self) -> None:
        cli = SEMANTIC_DIR / "contract_cli.py"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "oversized.json"
            path.write_bytes(b" " * (16 * 1024 * 1024 + 1))
            result = subprocess.run(
                [sys.executable, "-I", "-B", "-S", str(cli), "hash-record", str(path)],
                check=False,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
        self.assertEqual(result.returncode, 2)
        self.assertIn("ordinary record budget", result.stderr)

    def test_maximum_identity_set_has_sufficient_encoding_budget(self) -> None:
        identities = [f"{index:064x}" for index in range(262144)]
        self.assertRegex(
            set_identity("zero.semantic.maximum-set.experimental", identities),
            r"[0-9a-f]{64}",
        )


if __name__ == "__main__":
    unittest.main()
