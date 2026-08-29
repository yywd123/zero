from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest import mock

import build_output
import image_transaction


class ImageTransactionTests(unittest.TestCase):
    def test_build_output_failure_publishes_terminal_result(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            profile = {
                "debug_profile": "debug", "build": "build",
            }
            debug_profile = {
                "run": {"seed": 1}, "compiler": "gcc", "build_mode": "debug",
            }
            namespace = mock.Mock()
            with mock.patch.object(image_transaction.common, "REPO_ROOT", root), \
                    mock.patch("image_transaction.config.image_profile", return_value=profile), \
                    mock.patch("image_transaction.config.debug_profile", return_value=debug_profile), \
                    mock.patch("image_transaction.config.profile_identity", return_value="profile"), \
                    mock.patch("image_transaction.build.identity_for", return_value="build-id"), \
                    mock.patch("image_transaction.build.namespace_for", return_value=namespace), \
                    mock.patch.object(Path, "is_file", return_value=True), \
                    mock.patch(
                        "image_transaction._build_result_is_reusable",
                        side_effect=build_output.BuildOutputError("missing consumer lock"),
                    ):
                with self.assertRaises(build_output.BuildOutputError):
                    image_transaction.create("image", "reuse", "quiet")
            results = list((root / "output/scaffold-results/image").glob("*.json"))
            self.assertEqual(len(results), 1)
            terminal = image_transaction._read_json(results[0])
            self.assertEqual(terminal["status"], "ERROR")
            self.assertEqual(terminal["reason"], "BUILD_OUTPUT_UNAVAILABLE")


if __name__ == "__main__":
    unittest.main()
