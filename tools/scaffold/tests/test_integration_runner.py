from __future__ import annotations

import hashlib
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import common
import integration_runner
import prepared_input
from prepare_model import ResourceIdentity
from capture import read_receipt


class IntegrationRunnerTests(unittest.TestCase):
    def test_prepared_firmware_reaches_helper_as_closed_fd_input(self) -> None:
        payload = b"x"
        payload_digest = hashlib.sha256(payload).hexdigest()
        manifest = (
            "profile=active\niterations=1\nseed=7\ninject=[]\nterminal_policy=exit\n"
            "payload_id=ring3-smoke-flat-v1\npayload_size=1\n"
            f"payload_sha256={payload_digest}\n"
        ).encode("ascii")
        firmware = b"efi"
        firmware_digest = hashlib.sha256(firmware).hexdigest()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            esp = root / "esp"
            (esp / "efi/zero").mkdir(parents=True)
            (esp / "efi/boot").mkdir(parents=True)
            (esp / "efi/zero/test.mf").write_bytes(manifest)
            (esp / "efi/zero/ring3.bin").write_bytes(payload)
            efi = esp / "efi/boot/bootx64.efi"
            efi.write_bytes(firmware)
            receipt_dir = root / "receipt"
            descriptor = os.open(efi, os.O_RDONLY | os.O_CLOEXEC)

            def build_image(_source: Path, image_path: Path, _result_path: Path,
                            _members: list[tuple[str, str]]) -> dict[str, object]:
                image_path.write_bytes(b"image")
                return {"spec_identity": "spec", "identity": "result"}

            environment = {
                "ZERO_QEMU_RECEIPT_DIR": str(receipt_dir),
                "ZERO_QEMU_TIMEOUT": "1",
            }
            helper_preparation_identity = "c" * 64
            try:
                with prepared_input.prepare_file_v1(
                        descriptor, ResourceIdentity(firmware_digest, len(firmware))) as prepared, \
                        mock.patch.dict(os.environ, environment, clear=True), \
                        mock.patch("integration_runner.image.build_fat32_esp",
                                   side_effect=build_image), \
                        mock.patch("integration_runner.shutil.which", return_value="/usr/bin/qemu"), \
                        mock.patch("integration_runner.common.command_identity", return_value="qemu"), \
                        mock.patch("integration_runner.common.run_command") as run_command, \
                        mock.patch("integration_runner.integration_oracle.main", return_value=0):
                    def run_helper(command: list[str], **_kwargs: object) -> common.CommandResult:
                        verification_path = Path(command[command.index("--verification-result") + 1])
                        qemu_argv = command[command.index("--") + 1:]
                        verification_path.write_text(json.dumps({
                            "schema": "scaffold.qemu-prepared-input-verification.v1",
                            "preparation_record_identity": helper_preparation_identity,
                            "resource_identity": prepared.resource_identity.encode(),
                            "qemu_argv_identity": common.value_identity(qemu_argv),
                        }, sort_keys=True, separators=(",", ":")) + "\n", encoding="ascii")
                        return common.CommandResult(["helper"], 0, 0.1, False)

                    run_command.side_effect = run_helper
                    status = integration_runner.run_internal(
                        qemu_path="qemu-system-x86_64",
                        prepared_firmware=prepared,
                        source_esp=esp,
                        efi=efi,
                        expected_test_count=1,
                        environment=environment,
                        log_path=root / "runner.log",
                        output_mode="quiet",
                        symbols=efi,
                    )
                    firmware_fd = prepared.firmware_fd
                    record_fd = prepared.record_fd
                    expected_record_identity = prepared.record_identity
                    self.assertEqual(os.fstat(firmware_fd).st_size, len(firmware))
                    self.assertGreater(os.fstat(record_fd).st_size, 0)
            finally:
                os.close(descriptor)

            self.assertEqual(status.exit_code, 0)
            helper = run_command.call_args.args[0]
            self.assertEqual(run_command.call_args.kwargs["pass_fds"], (firmware_fd, record_fd))
            self.assertIn("--prepared-firmware-fd", helper)
            self.assertIn("--prepared-record-fd", helper)
            self.assertIn("--expected-record-identity", helper)
            self.assertIn("--expected-resource-identity", helper)
            self.assertEqual(
                helper[helper.index("--expected-record-identity") + 1],
                expected_record_identity,
            )
            qemu_argv = helper[helper.index("--") + 1:]
            firmware_references = [
                value for value in qemu_argv if "/proc/self/fd/" in value
            ]
            self.assertEqual(firmware_references, [
                f"if=pflash,format=raw,unit=0,readonly=on,file=/proc/self/fd/{firmware_fd}",
            ])

            receipt = read_receipt(receipt_dir / "runner-receipt.txt")
            self.assertNotIn("ovmf_path", receipt)
            self.assertNotIn("ovmf_sha256", receipt)
            self.assertEqual(receipt["firmware_owner"], "prepared-resource")
            self.assertEqual(
                receipt["firmware_identity"],
                "zero+resource:v1/file/v1?"
                f"sha256={firmware_digest}&size={len(firmware)}",
            )
            self.assertEqual(
                receipt["firmware_preparation_identity"], helper_preparation_identity,
            )
            self.assertEqual(receipt["qemu_argv_identity"], common.value_identity(qemu_argv))

    def test_firmware_input_rejects_manual_prepared_mix(self) -> None:
        arguments = mock.Mock(
            ovmf=Path("OVMF.fd"),
            prepared_input=object.__new__(prepared_input.PreparedInput),
        )
        with self.assertRaisesRegex(ValueError, "mutually exclusive"):
            integration_runner._firmware_input(arguments)


if __name__ == "__main__":
    unittest.main()
