#!/usr/bin/env python3
"""断言成员产物的内容身份：每个成员的二进制 == 父映像里它的那段字节。

R3-2（见 doc/roadmap/boot-environment.md 的 `## Bundle内容与成员独立化候选契约`）要求每个成员是
有自身 content identity 的独立产物。本脚本把那句话变成构建期可判定的断言：

  · 成员对象里有一个 `.text.production_member_*` section，且它自己 `global` 出恰好一对
    `*_start`/`*_end` 符号（成员自述边界，不靠命名约定）；
  · 该对象的 section 字节 == 该成员 objcopy 出来的二进制；
  · 父映像里这对符号的 vaddr 区间长度 == 该 section 长度，且映像内那段文件字节逐字节相同。

成员现在无条件进映像：`device-acceptance` lane 已删除（`doc/roadmap/com2-cutover.md`），
不再有 `%if ZERO_PRODUCTION_DEVICE_ACCEPTANCE` 之类的变体排除。若将来重新引入按变体裁剪，
两处事实（对象 section 与映像字节段）仍必须同时为空或同时存在。

断言的是\"成员产物就是被链接进映像的那段字节\"，不是\"成员是独立可执行的\"；后者要等启动路径改造
（R3-3）与交付路径（R5）。本脚本不判断成员该不该存在，只判断两处事实是否一致。
"""

import re
import subprocess
import sys
from pathlib import Path

MEMBER_SECTION_PREFIX = ".text.production_member_"
SEGMENT_RE = re.compile(
    r"^\s*LOAD\s+0x(?P<offset>[0-9a-f]+)\s+0x(?P<vaddr>[0-9a-f]+)"
    r"\s+0x[0-9a-f]+\s+0x(?P<filesz>[0-9a-f]+)",
    re.MULTILINE,
)
SECTION_RE = re.compile(
    r"^\s*\[\s*\d+\]\s+(?P<name>\S+)\s+\S+\s+(?P<addr>[0-9a-f]+)\s+(?P<off>[0-9a-f]+)"
    r"\s+(?P<size>[0-9a-f]+)",
    re.MULTILINE,
)
SYMBOL_RE = re.compile(
    r"^\s*\d+:\s+(?P<value>[0-9a-f]+)\s+\d+\s+(?P<type>\S+)\s+(?P<bind>\S+)"
    r"\s+\S+\s+\S+\s+(?P<name>\S+)$",
    re.MULTILINE,
)


def run(*args):
    return subprocess.run(args, capture_output=True, text=True, check=True).stdout


def read_sections(path):
    table = {}
    for match in SECTION_RE.finditer(run("readelf", "-SW", str(path))):
        table[match["name"]] = (
            int(match["addr"], 16), int(match["off"], 16), int(match["size"], 16)
        )
    return table


def read_symbols(path, binding=None):
    table = {}
    for match in SYMBOL_RE.finditer(run("readelf", "-sW", str(path))):
        if binding and match["bind"] != binding:
            continue
        table.setdefault(match["name"], int(match["value"], 16))
    return table


def main():
    argv = sys.argv[1:]
    if len(argv) < 4 or argv[1] != "--member" or (len(argv) - 1) % 3 != 0:
        raise SystemExit(
            "usage: check-member-artifacts.py <parent-elf> "
            "--member <member-object> <member-binary> [--member ...]"
        )
    image = Path(argv[0])
    pairs = [(Path(argv[i]), Path(argv[i + 1])) for i in range(2, len(argv), 3)]

    segments = [
        (int(m["offset"], 16), int(m["vaddr"], 16), int(m["filesz"], 16))
        for m in SEGMENT_RE.finditer(run("readelf", "-lW", str(image)))
    ]
    if not segments:
        raise SystemExit("check-member-artifacts: parent has no PT_LOAD segment")
    image_data = image.read_bytes()
    image_symbols = read_symbols(image)

    failures = []
    for obj, blob in pairs:
        member = obj.name[: -len(".nasm.o")] if obj.name.endswith(".nasm.o") else obj.stem
        sections = [
            (name, value) for name, value in read_sections(obj).items()
            if name.startswith(MEMBER_SECTION_PREFIX)
        ]
        payload = blob.read_bytes() if blob.exists() else b""
        if not sections:
            if payload:
                failures.append(f"{member}: 对象里没有成员section但二进制非空")
            else:
                print(f"  member {member}: absent in this variant (consistent)")
            continue
        if len(sections) != 1:
            failures.append(f"{member}: 对象里有 {len(sections)} 个成员section")
            continue
        section_name, (_, section_off, section_size) = sections[0]
        section_bytes = obj.read_bytes()[section_off:section_off + section_size]

        globals_ = read_symbols(obj, "GLOBAL")
        starts = [n for n in globals_ if n.endswith("_start")]
        ends = [n for n in globals_ if n.endswith("_end")]
        if len(starts) != 1 or len(ends) != 1 or starts[0][:-6] != ends[0][:-4]:
            failures.append(
                f"{member}: 期望恰好一对同前缀的 *_start/*_end，实际 {starts} {ends}"
            )
            continue
        start_name, end_name = starts[0], ends[0]
        if payload != section_bytes:
            failures.append(f"{member}: 二进制与对象section字节不一致")
            continue
        start = image_symbols.get(start_name)
        end = image_symbols.get(end_name)
        if start is None or end is None:
            failures.append(f"{member}: 父映像里缺少 {start_name}/{end_name}")
            continue
        if end - start != len(section_bytes):
            failures.append(
                f"{member}: 映像符号区间 {end - start} 字节 != section {len(section_bytes)} 字节"
            )
            continue
        file_offset = next(
            (off + (start - base) for off, base, size in segments
             if base <= start < base + size), None
        )
        if file_offset is None:
            failures.append(f"{member}: {start_name} 不落在任何可加载段内")
            continue
        if image_data[file_offset:file_offset + len(section_bytes)] != section_bytes:
            failures.append(f"{member}: 映像内字节与成员产物不一致")
            continue
        print(f"  member {member}: identity {len(section_bytes)} bytes via {section_name}")

    if failures:
        for failure in failures:
            print(f"check-member-artifacts: FAIL {failure}", file=sys.stderr)
        raise SystemExit(1)
    print("check-member-artifacts: PASS")


if __name__ == "__main__":
    main()
