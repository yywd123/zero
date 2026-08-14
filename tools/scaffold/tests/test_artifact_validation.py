from __future__ import annotations

import unittest
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import artifact_validation


class ArtifactValidationTests(unittest.TestCase):
    def test_lto_declares_build_metadata_prerequisites(self) -> None:
        self.assertEqual(
            artifact_validation.prerequisites(["lto"]),
            ["$(CONFIG_STAMP)", "$(firstword $(C_OBJS))"],
        )

    def test_prerequisites_are_deduplicated(self) -> None:
        self.assertEqual(
            artifact_validation.prerequisites(["lto", "lto"]),
            ["$(CONFIG_STAMP)", "$(firstword $(C_OBJS))"],
        )

    def test_unknown_validation_is_rejected(self) -> None:
        with self.assertRaisesRegex(ValueError, "unknown validation ID"):
            artifact_validation.validate_ids(["missing"])

    def test_integration_validation_builds_private_artifacts(self) -> None:
        self.assertEqual(
            artifact_validation.prerequisites(["integration-artifacts"]),
            [
                "$(REGISTRY_BROKER_ELF)",
                "$(RING3_SMOKE_SUPERVISOR_ELF)",
                "$(RING3_SMOKE_SUPERVISOR_BIN)",
                "$(INTEGRATION_RUNTIME_PAYLOAD_BIN)",
            ],
        )


if __name__ == "__main__":
    unittest.main()
