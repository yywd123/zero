import hashlib
import importlib.util
import subprocess
import tempfile
import unittest
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[3] / "scripts/read-integration-test-manifest.py"
WRITER = SCRIPT.with_name("write-integration-test-manifest.py")
SPEC = importlib.util.spec_from_file_location("read_manifest", SCRIPT)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class ManifestParserTests(unittest.TestCase):
    runtime_payload = b"ring3-flat-binary"

    def make_payload(self, **overrides):
        values = {
            "profile": "active",
            "iterations": "1",
            "seed": "7",
            "inject_mask": "0",
            "payload_id": "ring3-smoke-flat-v1",
            "payload_size": str(len(self.runtime_payload)),
            "payload_sha256": hashlib.sha256(self.runtime_payload).hexdigest(),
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
        self.assertEqual(
            MODULE.parse(payload, self.runtime_payload),
            (
                9, 11, 0x20, "endpoint-only", "ring3-smoke-flat-v1",
                len(self.runtime_payload), hashlib.sha256(self.runtime_payload).hexdigest(),
            ),
        )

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
                    MODULE.parse(payload, self.runtime_payload)

    def test_rejects_oversized_values_and_payloads(self):
        with self.assertRaises(ValueError):
            MODULE.parse(
                self.make_payload(**{"cfg.future": "x" * 4097}),
                self.runtime_payload,
            )
        with self.assertRaises(ValueError):
            MODULE.parse(b"x" * (64 * 1024 + 1), self.runtime_payload)

    def test_rejects_payload_metadata_and_content_mismatches(self):
        invalid = (
            {"payload_id": "other"},
            {"payload_size": "0"},
            {"payload_size": str(64 * 1024 + 1)},
            {"payload_size": "0x12"},
            {"payload_size": str(len(self.runtime_payload) + 1)},
            {"payload_sha256": "a" * 63},
            {"payload_sha256": "A" * 64},
            {"payload_sha256": "g" * 64},
            {"payload_sha256": "0" * 64},
            {"payload_path": "ring3.bin"},
        )
        for overrides in invalid:
            with self.subTest(overrides=overrides):
                with self.assertRaises(ValueError):
                    MODULE.parse(self.make_payload(**overrides), self.runtime_payload)

    def test_rejects_missing_and_duplicate_payload_fields(self):
        for key in ("payload_id", "payload_size", "payload_sha256"):
            lines = self.make_payload().decode().splitlines()
            missing = "\n".join(line for line in lines if not line.startswith(f"{key}="))
            duplicate = self.make_payload() + f"{key}=duplicate\n".encode()
            with self.subTest(key=key, case="missing"):
                with self.assertRaises(ValueError):
                    MODULE.parse(missing.encode(), self.runtime_payload)
            with self.subTest(key=key, case="duplicate"):
                with self.assertRaises(ValueError):
                    MODULE.parse(duplicate, self.runtime_payload)

    def test_writer_uses_staged_payload_metadata(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            payload_path = root / "ring3.bin"
            manifest_path = root / "test.mf"
            payload_path.write_bytes(self.runtime_payload)
            subprocess.run(
                [
                    "python3", str(WRITER), str(manifest_path), str(payload_path),
                    "9", "11", "0x20", "endpoint-only",
                ],
                check=True,
                capture_output=True,
                text=True,
            )
            self.assertEqual(
                MODULE.parse(manifest_path.read_bytes(), self.runtime_payload),
                (
                    9, 11, 0x20, "endpoint-only", "ring3-smoke-flat-v1",
                    len(self.runtime_payload),
                    hashlib.sha256(self.runtime_payload).hexdigest(),
                ),
            )


if __name__ == "__main__":
    unittest.main()
