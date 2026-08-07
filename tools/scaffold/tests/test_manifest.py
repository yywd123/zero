import importlib.util
import struct
import unittest
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[3] / "scripts/read-integration-test-manifest.py"
SPEC = importlib.util.spec_from_file_location("read_manifest", SCRIPT)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class ManifestParserTests(unittest.TestCase):
    def make_payload(self, **overrides):
        values = {
            "magic": MODULE.MAGIC,
            "version": MODULE.VERSION,
            "header_size": MODULE.HEADER.size,
            "total_size": MODULE.HEADER.size,
            "iterations": 1,
            "seed": 7,
            "inject_mask": 0,
            "profile_id": 0,
            "reserved": 0,
        }
        values.update(overrides)
        return MODULE.HEADER.pack(*(values[key] for key in (
            "magic", "version", "header_size", "total_size",
            "iterations", "seed", "inject_mask", "profile_id", "reserved")))

    def test_valid_manifest(self):
        self.assertEqual(
            MODULE.parse(self.make_payload(iterations=9, seed=11)),
            (9, 11, 0, "active"),
        )

    def test_rejects_malformed_header_and_runtime_values(self):
        for overrides in (
            {"magic": 0},
            {"version": 1},
            {"header_size": 0},
            {"total_size": 0},
            {"reserved": 1},
            {"iterations": 0},
            {"iterations": MODULE.MAX_ITERATIONS + 1},
            {"inject_mask": 0x40000000},
            {"profile_id": len(MODULE.PROFILES)},
        ):
            with self.subTest(overrides=overrides):
                with self.assertRaises(ValueError):
                    MODULE.parse(self.make_payload(**overrides))

        with self.assertRaises(ValueError):
            MODULE.parse(self.make_payload()[:-1])


if __name__ == "__main__":
    unittest.main()
