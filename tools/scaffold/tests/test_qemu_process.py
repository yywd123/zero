from __future__ import annotations

import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path


SCAFFOLD_DIR = Path(__file__).resolve().parents[1]
HELPER = SCAFFOLD_DIR / "qemu_process.py"


class QemuProcessTests(unittest.TestCase):
    def test_returns_child_status(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            result = subprocess.run(
                [
                    "python3", str(HELPER), "--timeout", "5",
                    "--qmp", str(root / "qmp.sock"),
                    "--timeout-marker", str(root / "timeout"),
                    "--log", str(root / "qemu.log"), "--",
                    "python3", "-c", "raise SystemExit(7)",
                ],
                check=False,
            )
            self.assertEqual(result.returncode, 7)
            self.assertFalse((root / "timeout").exists())

    def test_timeout_is_bounded_when_qmp_is_unavailable(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            started = time.monotonic()
            result = subprocess.run(
                [
                    "python3", str(HELPER), "--timeout", "1",
                    "--qmp", str(root / "missing.sock"),
                    "--timeout-marker", str(root / "timeout"),
                    "--log", str(root / "qemu.log"), "--",
                    "python3", "-c", "import time; time.sleep(30)",
                ],
                check=False,
                timeout=5,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertTrue((root / "timeout").is_file())
            self.assertLess(time.monotonic() - started, 4)


if __name__ == "__main__":
    unittest.main()
