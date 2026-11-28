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
    # 内核集成 suite 也消费 claim 内部 API，且不在 user/ 下（复审 2026-11-28 发现）：
    # src/integration/tests/device.c 注册为 integration_test_device_suite。
    "zero/int": ("zero/src/integration",),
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

    print("| 编号 | 宏 | 生产 | zero单测 | zero集成 | ones运行时 | ones驱动 | ones探针 | NASM成员 | 判定 |")
    print("|---|---|---|---|---|---|---|---|---|---|")
    for number, short, cells, nasm in rows:
        prod = cells["zero/prod"]
        probes = cells["ones/test"]
        if nasm:
            verdict = "NASM 成员在用（字面号）→ 不能删"
        elif prod:
            verdict = "生产在用 → 最后删"
        elif cells["zero/int"]:
            verdict = "内核集成 suite 在用 → 先删 suite"
        elif probes or cells["ones/drv"] or cells["ones/rt"]:
            verdict = "仅探针/驱动在用 → 先迁消费者"
        else:
            verdict = "**无消费者 → 可立即删**"
        nasm_cell = ",".join(Path(n).name for n in nasm) or "—"
        print(f"| 0x{number:x} | {short} | {prod} | {cells['zero/test']} | "
              f"{cells['zero/int']} | {cells['ones/rt']} | {cells['ones/drv']} | {probes} | "
              f"{nasm_cell} | {verdict} |")


def implementation_consumers(zero):
    """syscall 表面为零消费者 ≠ 实现可以删：内核集成 suite 调的是内部 API。"""
    roots = [zero / "src/integration", zero / "unittests", zero / "user"]
    patterns = ("device_claim_", "device_catalog_", "device_publication_",
                "device_discovery_", "claim_authority_", "claim_pio_", "claim_irq_",
                "claim_mmio_", "claim_profile_", "catalog_bootstrap_")
    hits = {}
    for root in roots:
        if not root.is_dir():
            continue
        for source in root.rglob("*"):
            if source.suffix not in (".c", ".h"):
                continue
            text = source.read_text(errors="replace")
            count = sum(text.count(p) for p in patterns)
            if count:
                hits[str(source.relative_to(zero))] = count
    return hits


def print_implementation_consumers(zero):
    hits = implementation_consumers(zero)
    print()
    print("## 实现消费者（syscall 表面为零也会出现在这里）")
    print()
    if not hits:
        print("（无）")
        return
    print("| 文件 | 内部 API 引用数 |")
    print("|---|---|")
    for path, count in sorted(hits.items(), key=lambda kv: -kv[1]):
        print(f"| {path} | {count} |")


if __name__ == "__main__":
    main()
    print_implementation_consumers(Path(__file__).resolve().parent.parent)
