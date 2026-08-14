from __future__ import annotations

import argparse
import io
import unittest
import tempfile
from pathlib import Path
from unittest import mock

import matrix


def arguments(*, continue_on_error: bool = False) -> argparse.Namespace:
    return argparse.Namespace(
        profile="example", output="quiet", filter=[],
        continue_on_error=continue_on_error,
    )


class MatrixRunTests(unittest.TestCase):
    def test_default_failure_policy_stops_at_first_failure(self) -> None:
        profile = {
            "profile": "qemu-topology", "execution": "sequential",
            "failure_policy": "fail-fast", "parameters": {},
        }
        with mock.patch("matrix.config.matrix_profile", return_value=profile), \
                mock.patch("matrix._instances", return_value=[{"qemu_smp": 1}, {"qemu_smp": 2}]), \
                mock.patch("matrix.debug.run", side_effect=[1, 0]) as run_debug:
            self.assertEqual(matrix.run(arguments()), 1)
        self.assertEqual(run_debug.call_count, 1)

    def test_continue_on_error_runs_remaining_instances(self) -> None:
        profile = {
            "profile": "qemu-topology", "execution": "sequential",
            "failure_policy": "fail-fast", "parameters": {},
        }
        with mock.patch("matrix.config.matrix_profile", return_value=profile), \
                mock.patch("matrix._instances", return_value=[{"qemu_smp": 1}, {"qemu_smp": 2}]), \
                mock.patch("matrix.debug.run", side_effect=[1, 0]) as run_debug:
            self.assertEqual(matrix.run(arguments(continue_on_error=True)), 1)
        self.assertEqual(run_debug.call_count, 2)

    def test_result_uses_identity_filename_and_prints_summary(self) -> None:
        profile = {
            "profile": "qemu-topology", "execution": "sequential",
            "failure_policy": "fail-fast", "parameters": {},
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            output = io.StringIO()
            with mock.patch("matrix.common.REPO_ROOT", root), \
                    mock.patch("matrix.config.matrix_profile", return_value=profile), \
                    mock.patch("matrix._instances", return_value=[{"qemu_smp": 1}]), \
                    mock.patch("matrix.debug.run", return_value=0), \
                    mock.patch("sys.stdout", output):
                self.assertEqual(matrix.run(arguments()), 0)
            results = list((root / "output/scaffold-results/matrix").glob("*.json"))
        self.assertEqual(len(results), 1)
        self.assertEqual(results[0].stem, matrix.common.value_identity({
            "schema": "scaffold.debug-matrix-result.v1",
            "matrix": "example",
            "profile": "qemu-topology",
            "execution": "sequential",
            "failure_policy": "fail-fast",
            "filters": [],
            "instances": [{
                "index": 1, "overrides": {"qemu_smp": 1},
                "status": "PASS", "result": None,
            }],
            "status": "PASS",
        }))
        self.assertIn("matrix example: PASS executed=1/1 policy=fail-fast", output.getvalue())
        self.assertIn(f"result: output/scaffold-results/matrix/{results[0].name}", output.getvalue())
        self.assertNotIn('"instances"', output.getvalue())


if __name__ == "__main__":
    unittest.main()
