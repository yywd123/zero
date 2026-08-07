import importlib.util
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
            "profile": "active",
            "iterations": "1",
            "seed": "7",
            "inject_mask": "0",
        }
        values.update(overrides)
        return "".join(f"{key}={value}\n" for key, value in values.items()).encode()

    def test_valid_manifest_and_unknown_config(self):
        payload = self.make_payload(
            profile="endpoint-only",
            iterations="09",
            seed="11",
            inject_mask="0x20",
            **{"cfg.future": "ignored=value"},
        )
        self.assertEqual(MODULE.parse(payload), (9, 11, 0x20, "endpoint-only"))

    def test_rejects_malformed_records_and_values(self):
        invalid = (
            b"profile=active\nprofile=endpoint-only\niterations=1\nseed=7\ninject_mask=0\n",
            b"profile=active\niterations=0\nseed=7\ninject_mask=0\n",
            b"profile=active\niterations=0b1\nseed=7\ninject_mask=0\n",
            b"profile=active\niterations=1\nseed=7\ninject_mask=0x40000000\n",
            b"profile=unknown\niterations=1\nseed=7\ninject_mask=0\n",
            b"profile=active\niterations=1\nseed=7\ninject_mask=0\nunknown=1\n",
            b"profile active\niterations=1\nseed=7\ninject_mask=0\n",
            b"profile =active\niterations=1\nseed=7\ninject_mask=0\n",
        )
        for payload in invalid:
            with self.subTest(payload=payload):
                with self.assertRaises(ValueError):
                    MODULE.parse(payload)

    def test_rejects_oversized_values_and_payloads(self):
        with self.assertRaises(ValueError):
            MODULE.parse(self.make_payload(**{"cfg.future": "x" * 4097}))
        with self.assertRaises(ValueError):
            MODULE.parse(b"x" * (64 * 1024 + 1))


if __name__ == "__main__":
    unittest.main()
