from __future__ import annotations

import hashlib
import io
import lzma
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path


SEMANTIC_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SEMANTIC_DIR))

from archive_inventory import InventoryBudget, InventoryError, inventory_archive  # noqa: E402
from contract import canonical_json_bytes  # noqa: E402


def _file(name: str, data: bytes, mode: int = 0o644) -> tuple[tarfile.TarInfo, bytes]:
    member = tarfile.TarInfo(name)
    member.mode = mode
    member.size = len(data)
    return member, data


def _directory(name: str) -> tuple[tarfile.TarInfo, None]:
    member = tarfile.TarInfo(name)
    member.type = tarfile.DIRTYPE
    member.mode = 0o755
    return member, None


def _symlink(name: str, target: str) -> tuple[tarfile.TarInfo, None]:
    member = tarfile.TarInfo(name)
    member.type = tarfile.SYMTYPE
    member.linkname = target
    return member, None


def _hardlink(name: str, target: str) -> tuple[tarfile.TarInfo, None]:
    member = tarfile.TarInfo(name)
    member.type = tarfile.LNKTYPE
    member.linkname = target
    return member, None


def _write_archive(
        path: Path,
        members: list[tuple[tarfile.TarInfo, bytes | None]],
        *,
        archive_format: int = tarfile.PAX_FORMAT) -> None:
    with tarfile.open(path, "w:xz", format=archive_format) as archive:
        for member, data in members:
            archive.addfile(member, None if data is None else io.BytesIO(data))


def _tar_bytes(members: list[tuple[tarfile.TarInfo, bytes | None]]) -> bytes:
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for member, data in members:
            archive.addfile(member, None if data is None else io.BytesIO(data))
    return output.getvalue()


def _identity(path: Path) -> tuple[int, str]:
    data = path.read_bytes()
    return len(data), hashlib.sha256(data).hexdigest()


def _rewrite_first_header(tar_data: bytes, offset: int, replacement: bytes) -> bytes:
    result = bytearray(tar_data)
    result[offset:offset + len(replacement)] = replacement
    result[148:156] = b" " * 8
    checksum = sum(result[0:512])
    result[148:156] = f"{checksum:06o}\0 ".encode("ascii")
    return bytes(result)


class ArchiveInventoryTests(unittest.TestCase):
    def test_safe_archive_is_inventoried_without_extraction(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            _write_archive(archive, [
                _directory("llvm/"),
                _directory("llvm/bin/"),
                _file("llvm/bin/clang", b"clang-bytes", 0o755),
                _symlink("llvm/bin/clang-link", "clang"),
                _file("llvm/LICENSE.txt", b"license"),
            ])
            size, digest = _identity(archive)
            report = inventory_archive(archive, expected_size=size, expected_sha256=digest)
            self.assertEqual(report["status"], "PASS")
            self.assertEqual(report["member_count"], 5)
            self.assertEqual(report["file_count"], 2)
            self.assertEqual(report["directory_count"], 2)
            self.assertEqual(report["symlink_count"], 1)
            self.assertEqual(report["top_levels"], ["llvm"])
            self.assertEqual(list(root.iterdir()), [archive])

    def test_absolute_and_dotdot_paths_are_rejected(self) -> None:
        for name in ("/escape", "llvm/../escape", "llvm//escape"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "fixture.tar.xz"
                _write_archive(archive, [_file(name, b"x")])
                size, digest = _identity(archive)
                with self.assertRaises(InventoryError):
                    inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_duplicate_normalized_path_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/file", b"a"), _file("llvm/file", b"b")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "duplicate"):
                inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_hardlink_and_escaping_symlink_are_rejected(self) -> None:
        cases = [
            [_file("llvm/file", b"x"), _hardlink("llvm/hard", "llvm/file")],
            [_symlink("llvm/link", "../../escape")],
            [_symlink("llvm/link", "missing")],
        ]
        for members in cases:
            with self.subTest(members=members), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "fixture.tar.xz"
                _write_archive(archive, members)
                size, digest = _identity(archive)
                with self.assertRaises(InventoryError):
                    inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_non_directory_ancestor_and_symlink_cycle_are_rejected(self) -> None:
        cases = [
            [_file("llvm", b"x"), _file("llvm/child", b"y")],
            [_directory("llvm/"), _symlink("llvm/a", "b"), _symlink("llvm/b", "a")],
        ]
        for members in cases:
            with self.subTest(members=members), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "fixture.tar.xz"
                _write_archive(archive, members)
                size, digest = _identity(archive)
                with self.assertRaises(InventoryError):
                    inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_missing_parent_directories_are_completed_deterministically(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/bin/clang", b"x")])
            size, digest = _identity(archive)
            report = inventory_archive(archive, expected_size=size, expected_sha256=digest)
            self.assertEqual(report["member_count"], 1)
            self.assertEqual(report["implied_directory_count"], 2)
            self.assertEqual(report["tree_entry_count"], 3)
            self.assertEqual(report["top_levels"], ["llvm"])

    def test_implied_directories_consume_tree_path_budget(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            _write_archive(archive, [_file("a/b/c", b"x")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "tree path bytes"):
                inventory_archive(
                    archive,
                    expected_size=size,
                    expected_sha256=digest,
                    budget=InventoryBudget(max_total_path_bytes=5),
                )

    def test_pax_and_special_members_are_rejected(self) -> None:
        cases: list[list[tuple[tarfile.TarInfo, bytes | None]]] = [
            [_file("llvm/" + "a" * 101, b"x")],
        ]
        for member_type in (tarfile.CHRTYPE, tarfile.BLKTYPE, tarfile.FIFOTYPE):
            member = tarfile.TarInfo("llvm/special")
            member.type = member_type
            cases.append([(member, None)])
        for members in cases:
            with self.subTest(members=members), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "fixture.tar.xz"
                _write_archive(archive, members)
                size, digest = _identity(archive)
                with self.assertRaisesRegex(InventoryError, "unsupported tar member type"):
                    inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_raw_redundant_directory_separator_is_rejected(self) -> None:
        tar_data = bytearray(_tar_bytes([_directory("llvm/")]))
        tar_data[0:100] = b"llvm//" + b"\0" * 94
        tar_data[148:156] = b" " * 8
        checksum = sum(tar_data[0:512])
        tar_data[148:156] = f"{checksum:06o}\0 ".encode("ascii")
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            archive.write_bytes(lzma.compress(bytes(tar_data), format=lzma.FORMAT_XZ))
            size, digest = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "not normalized"):
                inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_malformed_ustar_header_fields_are_rejected(self) -> None:
        base = _tar_bytes([_directory("llvm/")])
        malformed = [
            _rewrite_first_header(base, 263, b"XX"),
            _rewrite_first_header(base, 0, b"\0" * 100),
            _rewrite_first_header(base, 157, b"ignored\0"),
            _rewrite_first_header(base, 329, b"0000001\0"),
            _rewrite_first_header(base, 500, b"\1"),
        ]
        for tar_data in malformed:
            with self.subTest(tar_data=tar_data[:265]), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "fixture.tar.xz"
                archive.write_bytes(lzma.compress(tar_data, format=lzma.FORMAT_XZ))
                size, digest = _identity(archive)
                with self.assertRaises(InventoryError):
                    inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_nonzero_tar_tail_and_concatenated_xz_stream_are_rejected(self) -> None:
        first = _tar_bytes([_directory("llvm/")])
        second = _tar_bytes([_directory("other/")])
        archives = [
            lzma.compress(first + second, format=lzma.FORMAT_XZ),
            lzma.compress(first, format=lzma.FORMAT_XZ)
            + lzma.compress(second, format=lzma.FORMAT_XZ),
        ]
        for data in archives:
            with self.subTest(size=len(data)), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "fixture.tar.xz"
                archive.write_bytes(data)
                size, digest = _identity(archive)
                with self.assertRaises(InventoryError):
                    inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_non_block_aligned_zero_tail_is_rejected(self) -> None:
        tar_data = _tar_bytes([_directory("llvm/")]) + b"\0"
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            archive.write_bytes(lzma.compress(tar_data, format=lzma.FORMAT_XZ))
            size, digest = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "not aligned"):
                inventory_archive(archive, expected_size=size, expected_sha256=digest)

    def test_tree_identity_is_independent_of_archive_member_order(self) -> None:
        reports = []
        orders = [
            [_directory("llvm/"), _file("llvm/a", b"a"), _file("llvm/b", b"b")],
            [_directory("llvm/"), _file("llvm/b", b"b"), _file("llvm/a", b"a")],
        ]
        with tempfile.TemporaryDirectory() as directory:
            for index, members in enumerate(orders):
                archive = Path(directory) / f"fixture-{index}.tar.xz"
                _write_archive(archive, members)
                size, digest = _identity(archive)
                reports.append(inventory_archive(
                    archive, expected_size=size, expected_sha256=digest))
        self.assertEqual(
            reports[0]["llvm_tree_content_identity"],
            reports[1]["llvm_tree_content_identity"],
        )
        entries = [
            {
                "content_identity": None,
                "kind": "DIRECTORY",
                "link_target": None,
                "mode": "0555",
                "path": "llvm",
                "size": None,
            },
            {
                "content_identity": hashlib.sha256(b"a").hexdigest(),
                "kind": "FILE",
                "link_target": None,
                "mode": "0444",
                "path": "llvm/a",
                "size": 1,
            },
            {
                "content_identity": hashlib.sha256(b"b").hexdigest(),
                "kind": "FILE",
                "link_target": None,
                "mode": "0444",
                "path": "llvm/b",
                "size": 1,
            },
        ]
        expected = hashlib.sha256(
            b"Zero LLVM tree experimental\0" + canonical_json_bytes(entries)).hexdigest()
        self.assertEqual(reports[0]["llvm_tree_content_identity"], expected)

    def test_explicit_and_implied_directories_have_the_same_tree_identity(self) -> None:
        reports = []
        orders = [
            [_directory("llvm/"), _directory("llvm/bin/"), _file("llvm/bin/clang", b"x")],
            [_file("llvm/bin/clang", b"x")],
        ]
        with tempfile.TemporaryDirectory() as directory:
            for index, members in enumerate(orders):
                archive = Path(directory) / f"fixture-{index}.tar.xz"
                _write_archive(archive, members)
                size, digest = _identity(archive)
                reports.append(inventory_archive(
                    archive, expected_size=size, expected_sha256=digest))
        self.assertEqual(
            reports[0]["llvm_tree_content_identity"],
            reports[1]["llvm_tree_content_identity"],
        )

    def test_archive_path_symlink_is_not_followed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "fixture.tar.xz"
            link = root / "archive-link.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            link.symlink_to(archive.name)
            size, digest = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "not an ordinary file"):
                inventory_archive(link, expected_size=size, expected_sha256=digest)

    def test_fifo_archive_path_is_rejected_without_blocking(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            fifo = Path(directory) / "archive.fifo"
            fifo_path = str(fifo)
            import os
            os.mkfifo(fifo_path)
            with self.assertRaisesRegex(InventoryError, "not an ordinary file"):
                inventory_archive(fifo, expected_size=0, expected_sha256="0" * 64)

    def test_tar_stream_budget_is_checked_before_a_full_header_output(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            _write_archive(archive, [_directory("llvm/")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "tar stream bytes"):
                inventory_archive(
                    archive,
                    expected_size=size,
                    expected_sha256=digest,
                    budget=InventoryBudget(max_tar_stream_bytes=1),
                )

    def test_invalid_budget_is_rejected_before_archive_parsing(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "not-xz"
            archive.write_bytes(b"not an archive")
            for budget in (
                    InventoryBudget(max_tar_stream_bytes=-1),
                    InventoryBudget(max_members=True),
                    InventoryBudget(max_path_bytes=0)):
                with self.subTest(budget=budget), self.assertRaisesRegex(InventoryError, "budget"):
                    inventory_archive(
                        archive,
                        expected_size=len(b"not an archive"),
                        expected_sha256=hashlib.sha256(b"not an archive").hexdigest(),
                        budget=budget,
                    )

    def test_member_and_expanded_budgets_fail_closed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/a", b"aa"), _file("llvm/b", b"bb")])
            size, digest = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "member count"):
                inventory_archive(
                    archive,
                    expected_size=size,
                    expected_sha256=digest,
                    budget=InventoryBudget(max_members=1),
                )
            with self.assertRaisesRegex(InventoryError, "expanded file bytes"):
                inventory_archive(
                    archive,
                    expected_size=size,
                    expected_sha256=digest,
                    budget=InventoryBudget(max_expanded_file_bytes=3),
                )

    def test_archive_identity_mismatch_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "fixture.tar.xz"
            _write_archive(archive, [_file("llvm/file", b"x")])
            size, _ = _identity(archive)
            with self.assertRaisesRegex(InventoryError, "identity mismatch"):
                inventory_archive(archive, expected_size=size, expected_sha256="0" * 64)


if __name__ == "__main__":
    unittest.main()
