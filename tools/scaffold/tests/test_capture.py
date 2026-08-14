from __future__ import annotations

import tempfile
import unittest
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from capture import RECEIPT_REQUIRED, ReceiptError, read_receipt


class ReceiptTests(unittest.TestCase):
    def test_production_receipt_requires_oracle_identity(self) -> None:
        self.assertIn("oracle", RECEIPT_REQUIRED["production"])

    def test_rejects_duplicate_key(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("schema=one\nschema=two\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                read_receipt(path)

    def test_rejects_unknown_line_shape(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("not-a-record\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                read_receipt(path)

    def test_rejects_implicit_empty_value(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("inject=\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                read_receipt(path)

    def test_accepts_explicit_empty_array(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("inject=[]\n", encoding="utf-8")
            self.assertEqual(read_receipt(path), {"inject": []})


if __name__ == "__main__":
    unittest.main()
