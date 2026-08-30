from __future__ import annotations

import argparse
import hashlib
import lzma
import os
import stat
import sys
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Protocol

sys.path.insert(0, str(Path(__file__).resolve().parent))

from contract import ContractError, canonical_json_bytes


LLVM_ARCHIVE_SIZE = 2021269412
LLVM_ARCHIVE_SHA256 = "1ead36b3dfcb774b57be530df42bec70ab2d239fbce9889447c7a29a4ddc1ae6"
RAW_READ_BYTES = 1024 * 1024
TAR_BLOCK_BYTES = 512
ZERO_BLOCK = b"\0" * TAR_BLOCK_BYTES


class InventoryError(ValueError):
    pass


@dataclass(frozen=True)
class InventoryBudget:
    max_members: int = 262144
    max_single_file_bytes: int = 4 * 1024 * 1024 * 1024
    max_expanded_file_bytes: int = 64 * 1024 * 1024 * 1024
    max_tar_stream_bytes: int = 65 * 1024 * 1024 * 1024
    max_total_path_bytes: int = 256 * 1024 * 1024
    max_path_bytes: int = 4096
    max_report_candidates: int = 4096
    xz_memory_limit_bytes: int = 512 * 1024 * 1024


@dataclass(frozen=True)
class ArchiveInspection:
    report: dict[str, object]
    entries: tuple[dict[str, object], ...]


class _FileSink(Protocol):
    def begin_file(self, path: str, mode: str, size: int) -> None:
        ...

    def write_file(self, data: bytes) -> None:
        ...

    def finish_file(self, content_identity: str) -> None:
        ...

    def abort_file(self) -> None:
        ...


class _FDReader:
    def __init__(self, fd: int) -> None:
        self._fd = fd
        self.digest = hashlib.sha256()
        self.size = 0

    def read(self, size: int) -> bytes:
        try:
            data = os.read(self._fd, size)
        except OSError as error:
            raise InventoryError(f"archive read failed: {error}") from error
        if data:
            self.digest.update(data)
            self.size += len(data)
        return data


class _BoundedXZReader:
    def __init__(self, source: _FDReader, budget: InventoryBudget) -> None:
        self._source = source
        self._budget = budget
        self._decompressor = lzma.LZMADecompressor(
            format=lzma.FORMAT_XZ,
            memlimit=budget.xz_memory_limit_bytes,
        )
        self._finished = False
        self.expanded_size = 0

    def _produce(self, limit: int) -> bytes:
        if self._finished:
            return b""
        while True:
            remaining_budget = self._budget.max_tar_stream_bytes - self.expanded_size
            if remaining_budget < 0:
                raise InventoryError("tar stream byte budget is internally inconsistent")
            output_limit = min(limit, remaining_budget) if remaining_budget else 1
            compressed = self._source.read(RAW_READ_BYTES) if self._decompressor.needs_input else b""
            if self._decompressor.needs_input and not compressed:
                raise InventoryError("XZ stream ended before its end marker")
            try:
                output = self._decompressor.decompress(compressed, max_length=output_limit)
            except lzma.LZMAError as error:
                raise InventoryError(f"XZ decompression failed: {error}") from error
            if output:
                if not remaining_budget:
                    raise InventoryError(
                        f"tar stream bytes exceeds budget {self._budget.max_tar_stream_bytes}")
                self.expanded_size = _checked_add(
                    self.expanded_size,
                    len(output),
                    self._budget.max_tar_stream_bytes,
                    "tar stream bytes",
                )
            if self._decompressor.eof:
                if self._decompressor.unused_data:
                    raise InventoryError("trailing or concatenated XZ stream is forbidden")
                if self._source.read(1):
                    raise InventoryError("bytes after the XZ stream are forbidden")
                self._finished = True
            if output:
                return output
            if self._finished:
                return b""

    def read_exact(self, size: int) -> bytes:
        chunks: list[bytes] = []
        remaining = size
        while remaining:
            chunk = self._produce(remaining)
            if not chunk:
                raise InventoryError(f"tar stream truncated with {remaining} bytes still required")
            chunks.append(chunk)
            remaining -= len(chunk)
        return b"".join(chunks)

    def read_some(self, size: int) -> bytes:
        return self._produce(size)


def _checked_add(current: int, increment: int, limit: int, field: str) -> int:
    if increment < 0 or current > limit - increment:
        raise InventoryError(f"{field} exceeds budget {limit}")
    return current + increment


def _fd_snapshot(fd: int) -> tuple[int, int, int, int, int, int]:
    try:
        observed = os.fstat(fd)
    except OSError as error:
        raise InventoryError(f"cannot inspect archive fd: {error}") from error
    if not stat.S_ISREG(observed.st_mode):
        raise InventoryError("archive fd is not an ordinary file")
    return (
        observed.st_dev,
        observed.st_ino,
        observed.st_size,
        observed.st_mtime_ns,
        observed.st_ctime_ns,
        observed.st_mode,
    )


def _hash_fd(fd: int) -> tuple[int, str]:
    try:
        os.lseek(fd, 0, os.SEEK_SET)
    except OSError as error:
        raise InventoryError(f"cannot rewind archive fd: {error}") from error
    reader = _FDReader(fd)
    while reader.read(RAW_READ_BYTES):
        pass
    return reader.size, reader.digest.hexdigest()


def _validate_text(value: str, field: str, max_bytes: int) -> None:
    if not value:
        raise InventoryError(f"{field} is empty")
    if "\0" in value or "\\" in value:
        raise InventoryError(f"{field} contains forbidden NUL or backslash")
    encoded = value.encode("utf-8")
    if len(encoded) > max_bytes:
        raise InventoryError(f"{field} exceeds {max_bytes} UTF-8 bytes")
    if any(ord(character) < 0x20 or ord(character) == 0x7F for character in value):
        raise InventoryError(f"{field} contains control characters")


def _decode_tar_text(raw: bytes, field: str) -> str:
    terminator = raw.find(b"\0")
    if terminator >= 0:
        if any(raw[terminator:]):
            raise InventoryError(f"{field} has non-zero bytes after NUL terminator")
        raw = raw[:terminator]
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError as error:
        raise InventoryError(f"{field} is not UTF-8: {error}") from error


def _parse_tar_number(raw: bytes, field: str) -> int:
    if raw and raw[0] & 0x80:
        raise InventoryError(f"base-256 {field} is forbidden")
    stripped = raw.strip(b" \0")
    if not stripped:
        return 0
    if any(byte < ord("0") or byte > ord("7") for byte in stripped):
        raise InventoryError(f"invalid octal {field}")
    return int(stripped, 8)


def _parse_header(block: bytes, budget: InventoryBudget) -> tuple[str, str, int, int, str | None]:
    recorded_checksum = _parse_tar_number(block[148:156], "header checksum")
    calculated_checksum = sum(block[:148]) + 8 * ord(" ") + sum(block[156:])
    if recorded_checksum != calculated_checksum:
        raise InventoryError(
            f"tar header checksum mismatch: expected={recorded_checksum} calculated={calculated_checksum}")
    magic = block[257:263]
    version = block[263:265]
    if (magic, version) not in {(b"ustar\0", b"00"), (b"ustar ", b" \0")}:
        raise InventoryError(f"unsupported tar magic: {magic!r}")
    name = _decode_tar_text(block[0:100], "tar name")
    if not name:
        raise InventoryError("tar name is empty")
    _parse_tar_number(block[108:116], "owner uid")
    _parse_tar_number(block[116:124], "owner gid")
    _parse_tar_number(block[136:148], "modification time")
    _decode_tar_text(block[265:297], "owner name")
    _decode_tar_text(block[297:329], "group name")
    if magic == b"ustar\0":
        if _parse_tar_number(block[329:337], "device major") != 0:
            raise InventoryError("device major must be zero for supported member types")
        if _parse_tar_number(block[337:345], "device minor") != 0:
            raise InventoryError("device minor must be zero for supported member types")
        prefix = _decode_tar_text(block[345:500], "tar prefix")
        if any(block[500:512]):
            raise InventoryError("USTAR reserved padding is non-zero")
    else:
        _parse_tar_number(block[345:357], "GNU access time")
        _parse_tar_number(block[357:369], "GNU change time")
        if _parse_tar_number(block[369:381], "GNU offset") != 0:
            raise InventoryError("non-zero GNU offset is forbidden")
        if any(block[381:482]) or block[482:483] not in {b"\0", b"0"}:
            raise InventoryError("GNU sparse metadata is forbidden")
        if _parse_tar_number(block[483:495], "GNU real size") != 0 or any(block[495:512]):
            raise InventoryError("non-zero GNU extension metadata is forbidden")
        prefix = ""
    raw_path = f"{prefix}/{name}" if prefix else name
    type_byte = block[156:157]
    if type_byte in {b"\0", b"0"}:
        kind = "FILE"
    elif type_byte == b"5":
        kind = "DIRECTORY"
    elif type_byte == b"2":
        kind = "SYMLINK"
    else:
        raise InventoryError(f"unsupported tar member type {type_byte!r} for {raw_path!r}")
    path = _normalize_member_path(
        raw_path,
        is_directory=kind == "DIRECTORY",
        max_bytes=budget.max_path_bytes,
    )
    size = _parse_tar_number(block[124:136], "member size")
    mode = _parse_tar_number(block[100:108], "member mode")
    decoded_target = _decode_tar_text(block[157:257], f"link target for {path}")
    if kind != "SYMLINK" and decoded_target:
        raise InventoryError(f"non-symlink member has a link target: {path}")
    raw_target = decoded_target if kind == "SYMLINK" else None
    return path, kind, mode, size, raw_target


def _normalize_member_path(raw: str, *, is_directory: bool, max_bytes: int) -> str:
    _validate_text(raw, "member path", max_bytes + 1)
    if raw.startswith("/"):
        raise InventoryError(f"absolute member path is forbidden: {raw}")
    candidate = raw[:-1] if is_directory and raw.endswith("/") else raw
    if not candidate or candidate.endswith("/") or "//" in candidate:
        raise InventoryError(f"member path is not normalized: {raw}")
    parts = candidate.split("/")
    if any(part in {"", ".", ".."} for part in parts):
        raise InventoryError(f"member path contains empty/dot component: {raw}")
    normalized = PurePosixPath(*parts).as_posix()
    if normalized != candidate:
        raise InventoryError(f"member path changes under normalization: {raw}")
    _validate_text(normalized, "normalized member path", max_bytes)
    return normalized


def _resolve_symlink(path: str, raw_target: str, max_bytes: int) -> str:
    _validate_text(raw_target, f"symlink target for {path}", max_bytes)
    if raw_target.startswith("/"):
        raise InventoryError(f"absolute symlink target is forbidden: {path} -> {raw_target}")
    resolved = path.split("/")[:-1]
    for part in raw_target.split("/"):
        if part == "":
            raise InventoryError(f"symlink target has empty component: {path} -> {raw_target}")
        if part == ".":
            continue
        if part == "..":
            if not resolved:
                raise InventoryError(f"symlink target escapes root: {path} -> {raw_target}")
            resolved.pop()
        else:
            resolved.append(part)
    if not resolved:
        raise InventoryError(f"symlink target resolves to archive root: {path} -> {raw_target}")
    target = "/".join(resolved)
    _validate_text(target, f"resolved symlink target for {path}", max_bytes)
    return target


def _tree_identity(entries: list[dict[str, object]]) -> str:
    digest = hashlib.sha256()
    digest.update(b"Zero LLVM tree experimental\0[")
    for index, entry in enumerate(entries):
        if index:
            digest.update(b",")
        digest.update(canonical_json_bytes(entry, max_bytes=8192, max_container_items=6))
    digest.update(b"]")
    return digest.hexdigest()


def _candidate_role(path: str) -> str | None:
    basename = path.rsplit("/", 1)[-1]
    if path.endswith("/bin/clang"):
        return "compiler"
    if path.endswith("/bin/clang++"):
        return "compiler-driver"
    if path.endswith("/bin/llvm-config"):
        return "llvm-config"
    if "/lib/clang/" in path and path.endswith("/include/stddef.h"):
        return "resource-header"
    if basename.startswith(("libclang.so", "libclang-cpp.so", "libLLVM.so")):
        return "clang-library"
    return None


def _license_role(path: str) -> str | None:
    basename = path.rsplit("/", 1)[-1].upper()
    if basename.startswith("LICENSE"):
        return "license"
    if basename.startswith("NOTICE"):
        return "notice"
    if basename.startswith("COPYING"):
        return "copying"
    return None


def _complete_and_validate_tree(
        entries_by_path: dict[str, dict[str, object]],
        symlinks: dict[str, str],
        budget: InventoryBudget,
        archive_member_path_bytes: int) -> tuple[int, int]:
    implied_directories: set[str] = set()
    tree_path_bytes = archive_member_path_bytes
    for path in list(entries_by_path):
        parts = path.split("/")
        for index in range(1, len(parts)):
            parent = "/".join(parts[:index])
            parent_entry = entries_by_path.get(parent)
            if parent_entry is None:
                if parent not in implied_directories:
                    if len(entries_by_path) + len(implied_directories) >= budget.max_members:
                        raise InventoryError(
                            "tree entries exceed member budget while completing directories")
                    tree_path_bytes = _checked_add(
                        tree_path_bytes,
                        len(parent.encode("utf-8")),
                        budget.max_total_path_bytes,
                        "tree path bytes",
                    )
                    implied_directories.add(parent)
            elif parent_entry["kind"] != "DIRECTORY":
                raise InventoryError(f"member has non-directory ancestor: {path}: {parent}")
    for path in sorted(implied_directories):
        entries_by_path[path] = {
            "content_identity": None,
            "kind": "DIRECTORY",
            "link_target": None,
            "mode": "0555",
            "path": path,
            "size": None,
        }
    for path, target in symlinks.items():
        if target not in entries_by_path:
            raise InventoryError(f"symlink target is absent from archive: {path} -> {target}")
        seen = {path}
        current = target
        while current in symlinks:
            if current in seen:
                raise InventoryError(f"symlink cycle includes {path}")
            seen.add(current)
            current = symlinks[current]
    return len(implied_directories), tree_path_bytes


def _parse_tar(
        source: _BoundedXZReader,
        budget: InventoryBudget,
        file_sink: _FileSink | None = None,
) -> tuple[dict[str, object], list[dict[str, object]]]:
    entries_by_path: dict[str, dict[str, object]] = {}
    symlinks: dict[str, str] = {}
    required_candidates: list[dict[str, object]] = []
    license_candidates: list[dict[str, object]] = []
    member_count = 0
    file_count = 0
    directory_count = 0
    symlink_count = 0
    expanded_file_bytes = 0
    total_path_bytes = 0
    max_file_size = 0
    first_zero_seen = False

    while True:
        block = source.read_exact(TAR_BLOCK_BYTES)
        if block == ZERO_BLOCK:
            if first_zero_seen:
                break
            first_zero_seen = True
            continue
        if first_zero_seen:
            raise InventoryError("non-zero tar header follows the first zero end block")
        member_count = _checked_add(member_count, 1, budget.max_members, "member count")
        path, kind, archive_mode, size, raw_target = _parse_header(block, budget)
        total_path_bytes = _checked_add(
            total_path_bytes,
            len(path.encode("utf-8")),
            budget.max_total_path_bytes,
            "total path bytes",
        )
        if path in entries_by_path:
            raise InventoryError(f"duplicate normalized member path: {path}")

        content_identity: str | None = None
        link_target: str | None = None
        if kind == "FILE":
            if size > budget.max_single_file_bytes:
                raise InventoryError(f"member size exceeds budget: {path}: {size}")
            expanded_file_bytes = _checked_add(
                expanded_file_bytes,
                size,
                budget.max_expanded_file_bytes,
                "expanded file bytes",
            )
            digest = hashlib.sha256()
            remaining = size
            try:
                if file_sink is not None:
                    file_sink.begin_file(path, "0555" if archive_mode & 0o111 else "0444", size)
                while remaining:
                    chunk = source.read_exact(min(remaining, RAW_READ_BYTES))
                    digest.update(chunk)
                    if file_sink is not None:
                        file_sink.write_file(chunk)
                    remaining -= len(chunk)
                content_identity = digest.hexdigest()
                if file_sink is not None:
                    file_sink.finish_file(content_identity)
            except BaseException as primary_error:
                if file_sink is not None:
                    try:
                        file_sink.abort_file()
                    except BaseException as cleanup_error:
                        raise InventoryError(
                            f"file sink or parser failed ({primary_error}); "
                            f"sink abort also failed: {cleanup_error}") from primary_error
                raise
            padding_size = (-size) % TAR_BLOCK_BYTES
            if padding_size and any(source.read_exact(padding_size)):
                raise InventoryError(f"file padding is non-zero: {path}")
            content_identity = digest.hexdigest()
            mode: str | None = "0555" if archive_mode & 0o111 else "0444"
            file_count += 1
            max_file_size = max(max_file_size, size)
        elif kind == "DIRECTORY":
            if size != 0:
                raise InventoryError(f"directory has non-zero payload size: {path}")
            mode = "0555"
            directory_count += 1
        else:
            if size != 0 or raw_target is None:
                raise InventoryError(f"symlink has invalid payload metadata: {path}")
            link_target = _resolve_symlink(path, raw_target, budget.max_path_bytes)
            symlinks[path] = link_target
            mode = None
            symlink_count += 1

        entry: dict[str, object] = {
            "content_identity": content_identity,
            "kind": kind,
            "link_target": link_target,
            "mode": mode,
            "path": path,
            "size": size if kind == "FILE" else None,
        }
        entries_by_path[path] = entry
        role = _candidate_role(path)
        if role is not None:
            if len(required_candidates) >= budget.max_report_candidates:
                raise InventoryError("required candidate report exceeds budget")
            required_candidates.append({
                "content_identity": content_identity,
                "kind": kind,
                "link_target": link_target,
                "path": path,
                "role": role,
                "size": size if kind == "FILE" else None,
            })
        license_role = _license_role(path)
        if license_role is not None:
            if len(license_candidates) >= budget.max_report_candidates:
                raise InventoryError("license candidate report exceeds budget")
            license_candidates.append({
                "content_identity": content_identity,
                "kind": kind,
                "link_target": link_target,
                "path": path,
                "role": license_role,
                "size": size if kind == "FILE" else None,
            })

    while True:
        tail = source.read_some(RAW_READ_BYTES)
        if not tail:
            break
        if any(tail):
            raise InventoryError("non-zero data follows the tar end markers")
    if source.expanded_size % TAR_BLOCK_BYTES != 0:
        raise InventoryError("tar stream is not aligned to 512-byte blocks")

    implied_directory_count, tree_path_bytes = _complete_and_validate_tree(
        entries_by_path,
        symlinks,
        budget,
        total_path_bytes,
    )
    entries = [entries_by_path[path] for path in sorted(entries_by_path)]
    required_candidates.sort(key=lambda item: (str(item["role"]), str(item["path"])))
    license_candidates.sort(key=lambda item: (str(item["role"]), str(item["path"])))
    return {
        "directory_count": directory_count,
        "expanded_file_bytes": expanded_file_bytes,
        "file_count": file_count,
        "implied_directory_count": implied_directory_count,
        "license_candidates": license_candidates,
        "llvm_tree_content_identity": _tree_identity(entries),
        "max_file_size": max_file_size,
        "member_count": member_count,
        "required_candidates": required_candidates,
        "symlink_count": symlink_count,
        "top_levels": sorted(path.split("/", 1)[0] for path in entries_by_path if "/" not in path),
        "archive_member_path_bytes": total_path_bytes,
        "tree_path_bytes": tree_path_bytes,
        "tree_entry_count": len(entries),
    }, entries


def _validate_budget(budget: InventoryBudget) -> None:
    for field, value in vars(budget).items():
        if isinstance(value, bool) or not isinstance(value, int):
            raise InventoryError(f"budget {field} must be an integer")
        if value < 0 or value > (1 << 63) - 1:
            raise InventoryError(f"budget {field} is outside non-negative signed 64-bit range")
    for field in ("max_members", "max_path_bytes", "max_report_candidates", "xz_memory_limit_bytes"):
        if getattr(budget, field) == 0:
            raise InventoryError(f"budget {field} must be non-zero")


def _inspect_archive_fd(
        fd: int,
        *,
        expected_size: int,
        expected_sha256: str,
        budget: InventoryBudget = InventoryBudget(),
        file_sink: _FileSink | None = None) -> ArchiveInspection:
    _validate_budget(budget)
    if not isinstance(expected_size, int) or expected_size < 0:
        raise InventoryError("expected_size must be a non-negative integer")
    if len(expected_sha256) != 64 or any(character not in "0123456789abcdef" for character in expected_sha256):
        raise InventoryError("expected_sha256 must be 64 lowercase hexadecimal characters")
    initial_snapshot = _fd_snapshot(fd)
    if initial_snapshot[2] != expected_size:
        raise InventoryError(
            f"archive size mismatch: expected={expected_size} observed={initial_snapshot[2]}")
    observed_size, observed_sha256 = _hash_fd(fd)
    if observed_size != expected_size or observed_sha256 != expected_sha256:
        raise InventoryError(
            "archive identity mismatch: "
            f"expected_size={expected_size} observed_size={observed_size} "
            f"expected_sha256={expected_sha256} observed_sha256={observed_sha256}")
    if _fd_snapshot(fd) != initial_snapshot:
        raise InventoryError("archive fd changed during identity verification")

    os.lseek(fd, 0, os.SEEK_SET)
    raw_reader = _FDReader(fd)
    xz_reader = _BoundedXZReader(raw_reader, budget)
    parsed, entries = _parse_tar(xz_reader, budget, file_sink)
    if raw_reader.size != expected_size or raw_reader.digest.hexdigest() != expected_sha256:
        raise InventoryError("archive bytes changed between identity verification and parsing")
    if _fd_snapshot(fd) != initial_snapshot:
        raise InventoryError("archive fd changed during parsing")

    report: dict[str, object] = {
        "archive_sha256": expected_sha256,
        "archive_size": expected_size,
        "authoritative": False,
        "budgets": {
            "max_expanded_file_bytes": budget.max_expanded_file_bytes,
            "max_members": budget.max_members,
            "max_path_bytes": budget.max_path_bytes,
            "max_single_file_bytes": budget.max_single_file_bytes,
            "max_tar_stream_bytes": budget.max_tar_stream_bytes,
            "max_total_path_bytes": budget.max_total_path_bytes,
            "xz_memory_limit_bytes": budget.xz_memory_limit_bytes,
        },
        "diagnostic_format": "zero.semantic.archive-inventory-diagnostic.experimental",
        "status": "PASS",
    }
    report.update(parsed)
    return ArchiveInspection(report=report, entries=tuple(entries))


def inspect_archive(
        archive_path: Path,
        *,
        expected_size: int,
        expected_sha256: str,
        budget: InventoryBudget = InventoryBudget()) -> ArchiveInspection:
    if not hasattr(os, "O_NOFOLLOW"):
        raise InventoryError("platform does not provide O_NOFOLLOW")
    if not hasattr(os, "O_PATH"):
        raise InventoryError("platform does not provide O_PATH")
    path_flags = os.O_PATH | os.O_CLOEXEC | os.O_NOFOLLOW
    try:
        path_fd = os.open(archive_path, path_flags)
    except OSError as error:
        raise InventoryError(f"cannot open archive without following symlinks: {error}") from error
    fd: int | None = None
    try:
        initial_snapshot = _fd_snapshot(path_fd)
        fd = os.open(f"/proc/self/fd/{path_fd}", os.O_RDONLY | os.O_CLOEXEC)
        if _fd_snapshot(fd) != initial_snapshot:
            raise InventoryError("read fd does not refer to the verified archive inode")
        return _inspect_archive_fd(
            fd,
            expected_size=expected_size,
            expected_sha256=expected_sha256,
            budget=budget,
        )
    except OSError as error:
        raise InventoryError(f"cannot establish read fd for verified archive inode: {error}") from error
    finally:
        if fd is not None:
            os.close(fd)
        os.close(path_fd)


def inventory_archive(
        archive_path: Path,
        *,
        expected_size: int,
        expected_sha256: str,
        budget: InventoryBudget = InventoryBudget()) -> dict[str, object]:
    return inspect_archive(
        archive_path,
        expected_size=expected_size,
        expected_sha256=expected_sha256,
        budget=budget,
    ).report


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Non-authoritative bounded archive inventory; never writes archive members")
    parser.add_argument("archive", type=Path)
    parser.add_argument("--expected-size", type=int, default=LLVM_ARCHIVE_SIZE)
    parser.add_argument("--expected-sha256", default=LLVM_ARCHIVE_SHA256)
    return parser


def main(argv: list[str] | None = None) -> int:
    if not sys.flags.isolated or not sys.flags.no_site:
        print("archive inventory error: CLI requires CPython isolated mode with -I -S", file=sys.stderr)
        return 2
    arguments = _parser().parse_args(argv)
    try:
        report = inventory_archive(
            arguments.archive,
            expected_size=arguments.expected_size,
            expected_sha256=arguments.expected_sha256,
        )
        sys.stdout.buffer.write(canonical_json_bytes(report) + b"\n")
        return 0
    except (ContractError, InventoryError, OSError) as error:
        print(f"archive inventory error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
