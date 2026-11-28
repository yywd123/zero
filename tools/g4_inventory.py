"""统计 device 区每个 syscall 宏的消费者分布，用来排 G4 的删除顺序。

用法：python3 tools/g4_inventory.py [--zero ../zero] [--ones .]
输出 markdown 表：宏 → zero/user(生产) / zero/unittests / ones/runtime / ones/drivers / ones/tests
"""
import argparse
import re
from pathlib import Path

ZONE = {
    "zero/prod": ("zero/user",),
    "zero/test": ("zero/unittests",),
    "ones/rt": ("ones/runtime",),
    "ones/drv": ("ones/drivers",),
    "ones/test": ("ones/tests",),
}


def macros(zero):
    pattern = re.compile(r"#define\s+(ZERO_EXPERIMENTAL_[A-Z0-9_]*SYSCALL[A-Z0-9_]*)\s+(?:\\\s*\n\s*)?UINT64_C\(")
    found = {}
    for header in (zero / "include/zero/experimental").glob("*.h"):
        text = header.read_text(errors="replace").replace("\\\n", " ")
        for match in pattern.finditer(text):
            value = re.search(r'UINT64_C\((0x[0-9a-fA-F]+)\)',
                              text[match.start():match.start() + 400])
            if value:
                found[match.group(1)] = int(value.group(1), 16)
    return found


def wrapper_name(macro):
    """ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_READ → zero_experimental_device_pio_read"""
    short = macro.replace("ZERO_EXPERIMENTAL_DEVICE_SYSCALL_", "").lower()
    return "zero_experimental_device_" + short


def nasm_hits(zero, number):
    """NASM 成员把 syscall 号写成字面量（0x7f0001xx），符号扫描看不到。"""
    literal = "0x%x" % number
    hits = []
    for p in (zero / "src").rglob("*.nasm"):
        if literal in p.read_text(errors="replace"):
            hits.append(str(p.relative_to(zero)))
    return hits


def count(paths, name):
    total = 0
    for root in paths:
        if not Path(root).is_dir():
            continue
        for source in Path(root).rglob("*"):
            if source.suffix not in (".c", ".h", ".py", ".nasm"):
                continue
            try:
                total += source.read_text(errors="replace").count(name)
            except OSError:
                continue
    return total


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--zero", type=Path, default=Path("../zero"))
    parser.add_argument("--ones", type=Path, default=Path("."))
    args = parser.parse_args()
    zero, ones = args.zero.resolve(), args.ones.resolve()

    rows = []
    for name, number in sorted(macros(zero).items(), key=lambda kv: kv[1]):
        if not (0x7F000100 <= number <= 0x7F0001FF):
            continue  # 只看 Device 区
        # 宏名和包装名都要数：生产 init 用的是内联包装（view_revalidate 这种），
        # 只数宏会把"有人用"误判成零消费者（踩过，撤销过一次提交）。
        names = (name, wrapper_name(name))
        cells = {zone: sum(count([(zero if p.startswith("zero/") else ones)
                                  / p.split("/", 1)[1] for p in paths], n)
                          for n in names)
                 for zone, paths in ZONE.items()}
        nasm = nasm_hits(zero, number)
        rows.append((number, name.replace("ZERO_EXPERIMENTAL_DEVICE_SYSCALL_", ""), cells, nasm))

    print("| 编号 | 宏 | 生产 | zero单测 | ones运行时 | ones驱动 | ones探针 | NASM成员 | 判定 |")
    print("|---|---|---|---|---|---|---|---|---|")
    for number, short, cells, nasm in rows:
        prod = cells["zero/prod"]
        probes = cells["ones/test"]
        if nasm:
            verdict = "NASM 成员在用（字面号）→ 不能删"
        elif prod:
            verdict = "生产在用 → 最后删"
        elif probes or cells["ones/drv"] or cells["ones/rt"]:
            verdict = "仅探针/驱动在用 → 先迁消费者"
        else:
            verdict = "**无消费者 → 可立即删**"
        nasm_cell = ",".join(Path(n).name for n in nasm) or "—"
        print(f"| 0x{number:x} | {short} | {prod} | {cells['zero/test']} | "
              f"{cells['ones/rt']} | {cells['ones/drv']} | {probes} | {nasm_cell} | {verdict} |")


if __name__ == "__main__":
    main()
