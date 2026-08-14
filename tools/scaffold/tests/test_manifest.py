import hashlib
import tempfile
import unittest
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import integration_manifest as module


class ManifestParserTests(unittest.TestCase):
    runtime_payload = b"ring3-flat-binary"

    def make_payload(self, **overrides):
        values = {
            "profile": "active",
            "iterations": "1",
            "seed": "7",
            "inject": "[]",
            "terminal_policy": "exit",
            "payload_id": "ring3-smoke-flat-v1",
            "payload_size": str(len(self.runtime_payload)),
            "payload_sha256": hashlib.sha256(self.runtime_payload).hexdigest(),
        }
        values.update(overrides)
        return "".join(f"{key}={value}\n" for key, value in values.items()).encode()

    def test_named_injections_are_resolved(self):
        self.assertEqual(module.injection_mask(("boundary", "sched-commit")), 0x5)
        self.assertEqual(module.parse(
            self.make_payload(profile="endpoint-only", inject="[boundary,sched-commit]"),
            self.runtime_payload,
        )[2], 0x5)

    def test_valid_manifest_accepts_unknown_config(self):
        result = module.parse(self.make_payload(**{"cfg.future": '"ignored=value"'}), self.runtime_payload)
        self.assertEqual(result[0:4], (1, 7, 0, "active"))
        self.assertEqual(result[4], "exit")

    def test_rejects_malformed_records_and_values(self):
        invalid = (
            b"profile=active\nprofile=endpoint-only\niterations=1\nseed=7\ninject=[]\n",
            b"profile=active\niterations=0\nseed=7\ninject=[]\n",
            b"profile=active\niterations=0b1\nseed=7\ninject=[]\n",
            b"profile=active\niterations=1\nseed=7\ninject=unknown\n",
            b"profile=unknown\niterations=1\nseed=7\ninject=[]\n",
            b"profile=active\niterations=1\nseed=7\ninject=[]\nunknown=1\n",
            self.make_payload(terminal_policy="unknown"),
            b"profile active\niterations=1\nseed=7\ninject=[]\n",
        )
        for payload in invalid:
            with self.subTest(payload=payload):
                with self.assertRaises(ValueError):
                    module.parse(payload, self.runtime_payload)

    def test_writer_uses_staged_payload_metadata(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            payload_path = root / "ring3.bin"
            manifest_path = root / "test.mf"
            payload_path.write_bytes(self.runtime_payload)
            module.write(manifest_path, payload_path, 9, 11, ("boundary",), "endpoint-only")
            result = module.parse(manifest_path.read_bytes(), self.runtime_payload)
            self.assertEqual(result[0:4], (9, 11, 1, "endpoint-only"))

    def test_writer_records_hang_policy(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            payload_path = root / "ring3.bin"
            manifest_path = root / "test.mf"
            payload_path.write_bytes(self.runtime_payload)
            module.write(manifest_path, payload_path, 1, 7, (), "active", "hang-on-fault")
            self.assertEqual(module.parse(
                manifest_path.read_bytes(), self.runtime_payload,
            )[4], "hang-on-fault")


if __name__ == "__main__":
    unittest.main()
