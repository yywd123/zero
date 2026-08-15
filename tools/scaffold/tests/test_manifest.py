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

    def test_named_injections_are_preserved_exactly(self):
        self.assertEqual(module.INJECTIONS, (
            "boundary", "sched-prepare", "sched-commit", "ap-partial-start-fatal",
            "fatal-owner-nmi", "fatal-uart-busy", "fatal-stop",
        ))
        self.assertEqual(len(module.INJECTIONS), len(set(module.INJECTIONS)))
        self.assertEqual(module.parse(
            self.make_payload(profile="endpoint-only", inject="[sched-commit,boundary]"),
            self.runtime_payload,
        )[2], ("sched-commit", "boundary"))
        self.assertEqual(module.parse(
            self.make_payload(inject="[fatal-uart-busy]"), self.runtime_payload,
        )[2], ("fatal-uart-busy",))

    def test_valid_manifest_accepts_unknown_config(self):
        result = module.parse(self.make_payload(**{"cfg.future": '"ignored=value"'}), self.runtime_payload)
        self.assertEqual(result[0:4], (1, 7, (), "active"))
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
            self.make_payload(inject="[boundary,]"),
            self.make_payload(inject=" [boundary]"),
            self.make_payload(inject="[boundary, sched-commit]"),
            self.make_payload(inject='["boundary"]'),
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
            module.write(manifest_path, payload_path, 9, 11,
                         ("sched-commit", "boundary"), "endpoint-only")
            result = module.parse(manifest_path.read_bytes(), self.runtime_payload)
            self.assertEqual(result[0:4],
                             (9, 11, ("sched-commit", "boundary"), "endpoint-only"))

    def test_parser_and_writer_reject_duplicate_unknown_and_removed_aliases(self):
        removed_aliases = (
            "phase4-resource-child-quota", "phase4-resource-process-quota",
            "phase4-thread-stack", "phase4-thread-revalidate",
            "phase4-thread-cap-install", "phase4-endpoint-domain",
            "phase4-endpoint-owner-bind", "phase4-endpoint-cap-install",
            "phase4-wait-target-death", "phase4-wait-revoke",
        )
        invalid = (("boundary", "boundary"), ("unknown",), *((name,) for name in removed_aliases))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            payload_path = root / "ring3.bin"
            payload_path.write_bytes(self.runtime_payload)
            for selection in invalid:
                with self.subTest(selection=selection):
                    inject = "[" + ",".join(selection) + "]"
                    with self.assertRaises(ValueError):
                        module.parse(self.make_payload(inject=inject), self.runtime_payload)
                    with self.assertRaises(ValueError):
                        module.write(root / "test.mf", payload_path, 1, 7,
                                     selection, "active")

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
