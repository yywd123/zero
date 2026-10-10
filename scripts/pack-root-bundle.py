#!/usr/bin/env python3
"""将 x86_64 ET_EXEC 的 PT_LOAD 字节打包为 offset-0 experimental 启动索引。

这是外部描述生产者，不生成 Kernel header，不决定 Kernel authority。
Kernel 必须独立校验实际 sealed source；本工具成功不表示 root 已启动。
"""
import argparse
from pathlib import Path
import struct

PAGE = 4096
BUNDLE_LIMIT = 512 * 1024
IMAGE_LIMIT = 128 * 1024
# 窗口由 public ABI owner 读取，避免 packer 抄一份较宽的 canonical window。
import re
_ABI = (Path(__file__).resolve().parents[1] / "include/zero/abi.h").read_text()

def abi_address(name):
    match = re.search(rf"^#define {name} (0x[0-9a-fA-F]+)ULL$", _ABI, re.MULTILINE)
    if match is None:
        raise ValueError(f"public ABI address is unavailable: {name}")
    return int(match.group(1), 16)

USER_MIN = abi_address("ZERO_USER_VADDR_MIN")
USER_MAX = abi_address("ZERO_USER_VADDR_MAX")
MAGIC = b"ZEROBOOTINDEXEXP"


def page_range(address, size):
    if address % PAGE or size <= 0:
        raise ValueError("mapping must be page-aligned and nonempty")
    end = address + ((size + PAGE - 1) // PAGE) * PAGE
    if address < USER_MIN or end > USER_MAX:
        raise ValueError("mapping exceeds userspace window")
    return address, end


def pack(image, *, stack_base, stack_bytes, bootstrap_address, bundle_address,
         opaque_tail=b""):
    if len(image) < 64:
        raise ValueError("ELF header is truncated")
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", image)
    ident, kind, machine, version, entry, phoff, _, flags, ehsize, phsize, count, _, _, _ = header
    if (ident[:7] != b"\x7fELF\x02\x01\x01" or ident[7:] != bytes(9)
            or kind != 2 or machine != 62 or version != 1 or flags != 0
            or ehsize != 64 or phsize != 56 or not 1 <= count <= 8
            or phoff < 64 or phoff > len(image)
            or count * phsize > len(image) - phoff):
        raise ValueError("ELF must be bounded little-endian x86_64 ET_EXEC")
    if not 0 < stack_bytes <= 32 * PAGE or stack_bytes % PAGE:
        raise ValueError("stack size exceeds page budget")
    ranges = [page_range(stack_base, stack_bytes),
              page_range(bootstrap_address, PAGE)]
    segments = []
    mapped = 0
    entry_valid = False
    for i in range(count):
        ptype, protection, offset, address, _, filesz, memsz, alignment = struct.unpack_from(
            "<IIQQQQQQ", image, phoff + i * phsize)
        if (ptype != 1 or protection not in (4, 6, 5) or filesz > memsz
                or offset > len(image) or filesz > len(image) - offset
                or (alignment not in (0, 1) and
                    (alignment & (alignment - 1) or address % alignment != offset % alignment))):
            raise ValueError("ELF program segment has invalid type, protection or extent")
        interval = page_range(address, memsz)
        mapped += interval[1] - interval[0]
        if mapped > IMAGE_LIMIT:
            raise ValueError("root image exceeds mapping budget")
        ranges.append(interval)
        entry_valid |= protection == 5 and address <= entry < address + filesz
        segments.append((address, memsz, protection, image[offset:offset + filesz]))
    if not entry_valid:
        raise ValueError("ELF entry is not in file-backed RX bytes")
    index_bytes = 80 + 40 * len(segments)
    # 非root成员的布局由init的producer拥有；不增加Kernel索引字段或成员解释。
    bundle_bytes = index_bytes + sum(len(s[3]) for s in segments) + len(opaque_tail)
    if bundle_bytes > BUNDLE_LIMIT:
        raise ValueError("bundle exceeds source budget")
    ranges.append(page_range(bundle_address, bundle_bytes))
    for i, (start, end) in enumerate(ranges):
        if any(start < other_end and other_start < end
               for other_start, other_end in ranges[:i]):
            raise ValueError("root mapping ranges overlap")
    result = bytearray(MAGIC + struct.pack("<II7Q", index_bytes, len(segments),
        bundle_bytes, entry, stack_base, stack_bytes, bootstrap_address,
        bundle_address, 0))
    source_offset = index_bytes
    for address, memory, protection, payload in segments:
        result.extend(struct.pack("<QQQQII", source_offset, len(payload),
                                  address, memory, protection, 0))
        source_offset += len(payload)
    for _, _, _, payload in segments:
        result.extend(payload)
    result.extend(opaque_tail)
    return bytes(result)


def number(value):
    return int(value, 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--stack-base", type=number, default=USER_MAX - 32 * PAGE)
    parser.add_argument("--stack-bytes", type=number, default=32 * PAGE)
    parser.add_argument("--bootstrap-address", type=number, default=0x500000)
    parser.add_argument("--bundle-address", type=number, default=0x600000)
    parser.add_argument("--opaque-tail", type=Path,
                        help="追加init自行解释的字节；计入完整bundle预算与映射范围")
    args = parser.parse_args()
    try:
        tail = b""
        if args.opaque_tail is not None:
            # 只读预算+1即可拒绝大文件，不先把整个不受限输入装进host内存。
            with args.opaque_tail.open("rb") as stream:
                tail = stream.read(BUNDLE_LIMIT + 1)
        result = pack(args.elf.read_bytes(), stack_base=args.stack_base,
                      stack_bytes=args.stack_bytes,
                      bootstrap_address=args.bootstrap_address,
                      bundle_address=args.bundle_address, opaque_tail=tail)
    except (ValueError, OSError) as error:
        parser.exit(1, f"root bundle packer: {error}\n")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    temporary = args.output.with_name(args.output.name + ".tmp")
    temporary.write_bytes(result)
    temporary.replace(args.output)
    print(f"root bundle packed: bytes={len(result)} source={args.elf} output={args.output}")


if __name__ == "__main__":
    main()
