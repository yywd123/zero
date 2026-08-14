from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from structured_kv import StructuredKVError, format_fields, parse_fields


class StructuredKVTests(unittest.TestCase):
    def test_preserves_scalar_values_without_numeric_inference(self) -> None:
        self.assertEqual(
            parse_fields("cpu=000000000000000a qemu_smp=4"),
            {"cpu": "000000000000000a", "qemu_smp": "4"},
        )

    def test_supports_explicit_null_empty_string_and_array(self) -> None:
        self.assertEqual(
            parse_fields('missing=(null) message="" inject=[]'),
            {"missing": None, "message": "", "inject": []},
        )

    def test_supports_quoted_and_escaped_values(self) -> None:
        self.assertEqual(
            parse_fields(r'message="hello world, \"zero\"" items=["a,b","c d"]'),
            {"message": 'hello world, "zero"', "items": ["a,b", "c d"]},
        )

    def test_rejects_implicit_empty_values_and_duplicates(self) -> None:
        for text in ("inject=", "key=one key=two", "items=[a,]", "message=hello,world"):
            with self.subTest(text=text), self.assertRaises(StructuredKVError):
                parse_fields(text)

    def test_formats_round_trip_values(self) -> None:
        fields = {"message": "hello world", "inject": [], "missing": None, "literal": "(null)"}
        self.assertEqual(parse_fields(format_fields(fields)), fields)


if __name__ == "__main__":
    unittest.main()
