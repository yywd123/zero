from __future__ import annotations

import tempfile
import unittest
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from capture import ReceiptError, _read_receipt


class ReceiptTests(unittest.TestCase):
    def test_rejects_duplicate_key(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("schema=one\nschema=two\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                _read_receipt(path)

    def test_rejects_unknown_line_shape(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "receipt.txt"
            path.write_text("not-a-record\n", encoding="utf-8")
            with self.assertRaises(ReceiptError):
                _read_receipt(path)


if __name__ == "__main__":
    unittest.main()
