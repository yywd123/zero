from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import common
from image import ImageError, _normalize_members, verify_image_result


class ImageTests(unittest.TestCase):
    def test_normalizes_typed_members(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source_efi = root / "EFI"
            member = source_efi / "BOOT" / "BOOTX64.EFI"
            member.parent.mkdir(parents=True)
            member.write_bytes(b"efi")
            normalized = _normalize_members(source_efi, [("efi", "EFI/BOOT/BOOTX64.EFI")])
            self.assertEqual(normalized[0]["role"], "efi")
            self.assertEqual(normalized[0]["bytes"], 3)

    def test_rejects_paths_outside_efi(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            source_efi = Path(directory) / "EFI"
            source_efi.mkdir()
            with self.assertRaises(ImageError):
                _normalize_members(source_efi, [("payload", "../payload")])

    def test_rejects_duplicate_roles(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source_efi = root / "EFI"
            source_efi.mkdir()
            (source_efi / "one").write_bytes(b"one")
            (source_efi / "two").write_bytes(b"two")
            with self.assertRaises(ImageError):
                _normalize_members(source_efi, [("data", "EFI/one"), ("data", "EFI/two")])

    def test_verifies_result_and_rejects_artifact_mutation(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            artifact_path = root / "esp.img"
            artifact_path.write_bytes(b"image")
            spec = {
                "schema": "scaffold.image-spec.v1",
                "kind": "fat32-esp",
                "members": [],
            }
            result = {
                "schema": "scaffold.image-result.v1",
                "spec_identity": common.value_identity(spec),
                "spec": spec,
                "artifact": {
                    "path": str(artifact_path),
                    "bytes": 5,
                    "sha256": common.sha256_file(artifact_path),
                },
            }
            result["identity"] = common.value_identity(result)
            result_path = root / "result.json"
            common.write_json(result_path, result)
            self.assertEqual(verify_image_result(result_path)["identity"], result["identity"])
            artifact_path.write_bytes(b"changed")
            with self.assertRaises(ImageError):
                verify_image_result(result_path)


if __name__ == "__main__":
    unittest.main()
