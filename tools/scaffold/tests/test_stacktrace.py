from __future__ import annotations

import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from stacktrace import resolve_panic_callers


class StacktraceTests(unittest.TestCase):
    def test_resolves_caller_offsets_once(self) -> None:
        callers = [{"address": "ffff800000001000", "offset": "10"}, {"address": "ffff800000002000", "offset": "20"}]
        result = subprocess.CompletedProcess([], 0, "first\nfirst.c:1\nsecond\n??:0\n")
        with mock.patch("stacktrace.subprocess.run", return_value=result) as run:
            resolved = resolve_panic_callers(Path("libzero.so"), callers)
        self.assertEqual(resolved, ["  [0x10] first  (first.c:1)", "  [0x20] second"])
        self.assertEqual(run.call_args.kwargs["input"], "0x10\n0x20")
