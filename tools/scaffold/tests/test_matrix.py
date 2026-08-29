from __future__ import annotations

import argparse
import io
import unittest
import tempfile
from pathlib import Path
from unittest import mock

import matrix
import prepared_input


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

    def test_release_factory_creates_fresh_input_for_each_instance(self) -> None:
        profile = {
            "profile": "qemu-topology", "execution": "sequential",
            "failure_policy": "fail-fast", "parameters": {},
        }
        created: list[object] = []

        def factory(_key: str) -> prepared_input.PreparedInput:
            value = mock.Mock(spec=prepared_input.PreparedInput)
            created.append(value)
            return value

        def run_debug(namespace: argparse.Namespace, *, release_firmware: object,
                      release_execution_inputs: object) -> int:
            self.assertIsNotNone(release_execution_inputs)
            namespace.firmware_evidence = {
                "preparation_record_identity": "a" * 64,
                "qemu_argv_identity": "b" * 64,
            }
            self.assertIs(release_firmware, created[-1])
            return 0

        args = arguments()
        with mock.patch("matrix.config.matrix_profile", return_value=profile), \
                mock.patch("matrix._instances", return_value=[{"qemu_smp": 1}, {"qemu_smp": 2}]), \
                mock.patch("matrix.debug.run", side_effect=run_debug):
            self.assertEqual(matrix.run(
                args, release_firmware_factory=factory,
                release_consumer_prefix="topology",
                release_execution_inputs={"firmware": {}},
            ), 0)
        self.assertEqual(len(created), 2)
        self.assertIsNot(created[0], created[1])
        for value in created:
            value.close.assert_called_once_with()

    def test_interrupt_records_started_instance_before_propagating(self) -> None:
        profile = {
            "profile": "qemu-topology", "execution": "sequential",
            "failure_policy": "fail-fast", "parameters": {},
        }
        firmware = mock.Mock(spec=prepared_input.PreparedInput)
        args = arguments()
        with mock.patch("matrix.config.matrix_profile", return_value=profile), \
                mock.patch("matrix._instances", return_value=[{"qemu_smp": 1}]), \
                mock.patch("matrix.debug.run", side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):
                matrix.run(
                    args, release_firmware_factory=lambda _key: firmware,
                    release_consumer_prefix="topology",
                    release_execution_inputs={"firmware": {}},
                )
        self.assertEqual(args.instance_results[0]["status"], "FAIL")
        self.assertEqual(args.instance_results[0]["error"], "INTERRUPTED")
        firmware.close.assert_called_once_with()

    def test_close_failure_closes_started_instance_as_handoff_failure(self) -> None:
        profile = {
            "profile": "qemu-topology", "execution": "sequential",
            "failure_policy": "fail-fast", "parameters": {},
        }
        firmware = mock.Mock(spec=prepared_input.PreparedInput)
        firmware.close.side_effect = OSError("close failed")
        args = arguments()
        with mock.patch("matrix.config.matrix_profile", return_value=profile), \
                mock.patch("matrix._instances", return_value=[{"qemu_smp": 1}]), \
                mock.patch("matrix.debug.run", return_value=0):
            self.assertEqual(matrix.run(
                args, release_firmware_factory=lambda _key: firmware,
                release_consumer_prefix="topology",
                release_execution_inputs={"firmware": {}},
            ), 1)
        self.assertEqual(args.instance_results[0]["status"], "FAIL")
        self.assertEqual(args.instance_results[0]["error"], "HANDOFF_ERROR")

    def test_close_failure_does_not_replace_primary_interrupt(self) -> None:
        profile = {
            "profile": "qemu-topology", "execution": "sequential",
            "failure_policy": "fail-fast", "parameters": {},
        }
        firmware = mock.Mock(spec=prepared_input.PreparedInput)
        firmware.close.side_effect = OSError("close failed")
        interrupt = KeyboardInterrupt()
        args = arguments()
        with mock.patch("matrix.config.matrix_profile", return_value=profile), \
                mock.patch("matrix._instances", return_value=[{"qemu_smp": 1}]), \
                mock.patch("matrix.debug.run", side_effect=interrupt):
            with self.assertRaises(KeyboardInterrupt) as raised:
                matrix.run(
                    args, release_firmware_factory=lambda _key: firmware,
                    release_consumer_prefix="topology",
                    release_execution_inputs={"firmware": {}},
                )
        self.assertIs(raised.exception, interrupt)
        self.assertEqual(args.instance_results[0]["status"], "FAIL")
        self.assertEqual(args.instance_results[0]["error"], "HANDOFF_ERROR")


if __name__ == "__main__":
    unittest.main()
