#!/usr/bin/env python3
"""跨模块的符号流向查询 —— 谁产出、谁消费。

为什么需要它：读一个不熟悉的模块时，最费时间的不是找到代码，而是搞清楚
它对外承诺了什么、这些东西又被谁拿走。头文件会骗人（里面大半是内部 API），
所以这里按**实际引用**算，不按目录结构猜。

数据全部来自 include 与带词边界的符号引用 —— 是事实，不是推断。
值层面的数据流（"这个值从哪来"）不在这里，那是另一件事，不该混进来。

用法：
    query.py mods                全仓模块关系概览
    query.py mods <模块>          某个模块的 in / out 明细
    query.py syms <模块>          某个模块导出了什么、各被谁用
    query.py use <符号>           某个符号被哪些模块消费（可给多个）

    --json        输出 JSON（给脚本和 agent 用）；默认给人看
    --root <dir>  仓库根，默认从当前目录往上找
"""

from __future__ import annotations

import argparse
import collections
import json
import re
import sys
from pathlib import Path

# ── 从头文件里抽出"这个头对外提供了什么" ───────────────────────
# 只收名字足够长的：短名字（`it`、`ret`）噪音太多，而且本来也不会被跨模块使用。
FUNC = re.compile(r"^[ \t]*(?:[A-Za-z_][\w \t\*]*?[ \t\*])([a-z_]\w{3,})[ \t]*\(", re.M)
# typedef 要分两种写法，否则 `typedef struct { ... int base; ... } foo_t;`
# 会在第一个分号处截断，把 struct 的成员名（base/lock/kind…）当成类型名抽出来。
TYPE_RECORD = re.compile(
    r"^[ \t]*typedef\s+(?:struct|union|enum)\b[^{;]*\{[^}]*\}\s*(\w{4,})\s*;", re.M | re.S)
TYPE_SIMPLE = re.compile(
    r"^[ \t]*typedef\s+(?!(?:struct|union|enum)\b)[^;{}]*?\b(\w{4,})\s*;", re.M)
# struct/union/enum 的 tag 本身也是对外符号（`enum device_identity { … }`）
TAG = re.compile(r"^[ \t]*(?:typedef\s+)?(?:struct|union|enum)\s+(\w{4,})\s*(?:\{|$)", re.M)
MACRO = re.compile(r"^[ \t]*#\s*define\s+([A-Z][A-Z0-9_]{3,})", re.M)
EXTERN = re.compile(r"^[ \t]*extern\s+[^;()]*?\b(\w{4,})\s*[\[;]", re.M)

SCAN_SUFFIX = (".c", ".h", ".S")


def _is_interface_name(name: str) -> bool:
    """这个名字像不像对外接口。

    匿名 struct 的 typedef 可以叫成任何东西（项目里就有一个 `} detail;`），
    这种通用词一旦进索引，会在全仓到处误匹配。项目自己的命名是
    `device_claim_transaction_t` 这种，所以要求名字带下划线，或者足够长。
    """
    return "_" in name or len(name) >= 10


def find_root(start: Path) -> Path:
    for p in [start, *start.parents]:
        if (p / "include").is_dir() and (p / "src").is_dir():
            return p
    raise SystemExit("找不到仓库根（需要同时有 include/ 和 src/）")


def source_files(root: Path):
    for base in ("src", "include", "user", "unittests"):
        d = root / base
        if not d.is_dir():
            continue
        for p in d.rglob("*"):
            if p.is_file() and p.suffix in SCAN_SUFFIX and not any(
                    "third" in part for part in p.parts):
                yield p


def module_of(root: Path, rel: str) -> str:
    """仓库相对路径 → 模块名。

    用**目录**而不是文件名：头文件的组织本来就没和源目录一一对应
    （src/kernel/capability/ 对应的是 include/kernel/capability.h，而后者直接躺在
    include/kernel/ 下），硬凑对齐反而是假精确。所以 include/ 与 src/ 都保留前缀，
    如实反映两侧各自的目录层级。
    """
    parts = rel.split("/")
    head = parts[0]
    if head not in ("src", "include", "user", "unittests"):
        return head
    rest = parts[1:-1] if "." in parts[-1] else parts[1:]
    if head == "include":
        stem = parts[-1].rsplit(".", 1)[0]
        return "/".join(["include"] + rest[:2] + [stem]) if rest else f"include/{stem}"
    return "/".join(rest[:2]) if rest else head          # 消费侧不带 src/ 前缀


class Index:
    """仓库的符号产出与引用。

    exports  符号 → 定义它的头文件（可能有多个同名定义，如实全部列出）
    refs     符号 → Counter(使用它的模块 → 出现次数)
    """

    def __init__(self, root: Path):
        self.root = root
        self.exports: dict[str, list[str]] = {}
        self.kinds: dict[str, str] = {}          # 符号 → func/type/tag/macro/var
        self.refs: dict[str, collections.Counter] = {}
        # 文件粒度：判断"零引用"必须能排除掉声明它的那个头本身，
        # 只按模块聚合会把声明行也算成一次使用。
        self.ref_files: dict[str, set[str]] = {}
        self._build()

    def _build(self) -> None:
        exports: dict[str, set[str]] = collections.defaultdict(set)
        kinds: dict[str, str] = {}
        for p in source_files(self.root):
            rel = p.relative_to(self.root).as_posix()
            if not rel.startswith("include/"):
                continue
            try:
                txt = p.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            for kind, rx in (("func", FUNC), ("type", TYPE_RECORD), ("type", TYPE_SIMPLE),
                             ("tag", TAG), ("macro", MACRO), ("var", EXTERN)):
                for m in rx.finditer(txt):
                    sym = m.group(1)
                    exports[sym].add(rel)
                    kinds.setdefault(sym, kind)
        self.exports = {k: sorted(v) for k, v in exports.items() if _is_interface_name(k)}
        self.kinds = {k: v for k, v in kinds.items() if k in self.exports}

        # 一次扫描用一条大正则匹配所有符号，比每个符号各扫一遍快得多
        names = sorted(self.exports, key=len, reverse=True)
        if not names:
            return
        pat = re.compile(r"\b(" + "|".join(re.escape(n) for n in names) + r")\b")
        refs: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
        ref_files: dict[str, set[str]] = {}
        for p in source_files(self.root):
            rel = p.relative_to(self.root).as_posix()
            mod = module_of(self.root, rel)
            try:
                txt = p.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            for m in pat.finditer(txt):
                sym = m.group(1)
                refs[sym][mod] += 1
                ref_files.setdefault(sym, set()).add(rel)
        self.refs = refs
        self.ref_files = ref_files

    def owner_modules(self, sym: str) -> set[str]:
        return {module_of(self.root, h) for h in self.exports.get(sym, [])}

    def consumers(self, sym: str, drop_owners: bool = True) -> collections.Counter:
        """谁在用这个符号。默认剔除产出它的模块自己 —— 内部使用不算消费。"""
        cnt = collections.Counter(self.refs.get(sym, {}))
        if drop_owners:
            for mod in self.owner_modules(sym):
                cnt.pop(mod, None)
        return cnt

    def module_exports(self, mod: str) -> list[str]:
        """某模块导出的符号。

        产出侧（include/kernel/device_claim.h）和消费侧（kernel/device）的模块名
        本来就不是一套体系，所以这里用"路径包含"匹配，两侧都能命中。
        """
        return sorted(s for s, hs in self.exports.items()
                      if any(mod in h for h in hs))

    def dependencies(self, mod: str) -> collections.Counter:
        """这个模块用了别人的哪些符号 —— 按产出模块聚合。"""
        out: collections.Counter = collections.Counter()
        for sym, cnt in self.refs.items():
            if mod not in cnt:
                continue
            for owner in self.owner_modules(sym):
                if owner != mod and sym.startswith(tuple()):
                    out[owner] += cnt[mod]
        return out


TEST_MODS = ("integration", "unittests")


def coarse(mod: str) -> str:
    """把细粒度名（include/arch/x86_64/vtd）压回模块粒度（arch/x86_64），
    只用于判断"是不是同一个模块在用自己"。"""
    m = mod.replace("include/", "")
    parts = m.split("/")
    return "/".join(parts[:2]) if len(parts) >= 2 else parts[0]


def scan_unused(idx: Index, filt: str = "") -> list[tuple[str, list[str], int, str]]:
    """找出对外头里声明了、但没人消费的符号。

    分两类，因为处置完全不同：
      zero           全仓（含测试）零引用 —— 这才是 unwired_candidates.py 说的"零引用"，
                     真死代码只可能出在这一类。
      internal-only  只有产出它的模块自己在用 —— 把内部 API 放在公开头里，
                     通常是正常的，但它让"模块的对外界面"看起来比实际宽。
    """
    out = []
    owners_cache: dict[str, set[str]] = {}
    for sym, heads in idx.exports.items():
        if filt and not any(filt in h for h in heads):
            continue
        # 声明它的头之外，还有哪些文件碰过这个名字
        others = idx.ref_files.get(sym, set()) - set(heads)
        if not others:
            # 类型/宏定义一次就够，文本上没别处提到不代表没用 —— 只有函数才按此判死
            out.append((sym, heads, 0, "zero" if idx.kinds.get(sym) == "func" else "zero-other"))
            continue
        touched = {module_of(idx.root, f) for f in others}
        owners = owners_cache.setdefault(
            sym, {module_of(idx.root, h) for h in heads})
        if touched <= owners:
            out.append((sym, heads, len(idx.ref_files.get(sym, ())), "internal-only"))
    out.sort(key=lambda r: (r[3], -r[2]))
    return out


def human_unused(rows, filt: str) -> str:
    zero = [r for r in rows if r[3] == "zero"]
    other = [r for r in rows if r[3] == "zero-other"]
    inner = [r for r in rows if r[3] == "internal-only"]
    head = f"对外头里声明但没人消费的符号" + (f"（过滤 {filt}）" if filt else "")
    out = [f"{head}：函数零引用 {len(zero)} 个，仅自用 {len(inner)} 个，"
           f"类型/宏等无人引用 {len(other)} 个", ""]
    out.append("  ── 函数且全仓零引用（真死代码只可能出在这一类）──")
    for sym, heads, _, _ in zero[:80]:
        out.append(f"    {sym:52s} {heads[0]}")
    if len(zero) > 80:
        out.append(f"    …共 {len(zero)} 个")
    out.append("")
    out.append("  ── 只有产出模块自己用（多半正常，但会让模块界面显得比实际宽）──")
    for sym, heads, n, _ in inner[:25]:
        out.append(f"    {sym:52s} 自用 {n:4d} 次 · {heads[0]}")
    if len(inner) > 25:
        out.append(f"    …共 {len(inner)} 个")
    return "\n".join(out)


def human_mods(idx: Index, limit: int, with_tests: bool = False) -> str:
    """全仓概览：谁被消费得最多（跨模块引用强度）。

    默认跳过测试与第三方 —— 测试会到处引用实现细节，那些引用不代表架构关系，
    量一大就把真正的依赖淹了。
    """
    edges: collections.Counter = collections.Counter()
    for sym, owners in idx.exports.items():
        cnt = idx.consumers(sym)
        for o in owners:
            om = module_of(idx.root, o)
            for consumer, n in cnt.items():
                if coarse(consumer) == coarse(om):
                    continue                      # 同一个模块用自己，不算模块间的边
                if not with_tests and (consumer.startswith(TEST_MODS) or "third" in consumer
                                       or consumer.startswith("integration")):
                    continue
                edges[(om, consumer)] += n
    lines = [f"模块之间的引用强度（跨模块符号引用次数）共 {len(edges)} 条边"]
    lines.append("")
    lines.append("  产出方 → 消费方                                   次数")
    for (a, b), n in edges.most_common(limit):
        lines.append(f"  {a:26s} → {b:26s} {n:5d}")
    return "\n".join(lines)


def human_module(idx: Index, mod: str) -> str:
    syms = idx.module_exports(mod)
    if not syms:
        # 头的路径和源目录名不是一套体系（src/drv/bus/pci.c 的头是 include/drv/pci.h），
        # 找错很正常 —— 所以给出实际的候选片段，而不是一句"没有"。
        segs = collections.Counter()
        for heads in idx.exports.values():
            for h in heads:
                for part in h.split("/")[1:-1]:
                    if mod.split("/")[-1] in part or part in mod:
                        segs[part] += 1
        hint = "，".join(s for s, _ in segs.most_common(6))
        return (f"没有模块 {mod}（或它不导出符号）。\n"
                + (f"输出头里相近的路径段：{hint}\n" if hint else "")
                + "提示：mods 按**头文件路径**匹配，头常在 include/<层>/ 下而不在源目录名下。")
    used, unused = [], []
    for s in syms:
        c = idx.consumers(s)
        (used if c else unused).append((s, c))
    used.sort(key=lambda kv: -sum(kv[1].values()))

    out = [f"模块 {mod}：导出 {len(syms)} 个符号，其中 {len(used)} 个被别的模块用到", ""]
    out.append("  ── 去路：被谁消费 ──")
    if not used:
        out.append("      （没有）")
    for s, c in used:
        out.append(f"    {s:44s} ← {', '.join(f'{m}×{n}' for m, n in c.most_common(6))}")
    out.append("")
    out.append(f"  ── 没被任何模块消费的：{len(unused)} 个 ──")
    for s, _ in unused[:40]:
        out.append(f"    {s}")
    if len(unused) > 40:
        out.append(f"    …共 {len(unused)} 个")
    out.append("")
    out.append("  ── 来源：它依赖谁 ──")
    for m, n in idx.dependencies(mod).most_common(14):
        out.append(f"    {m:26s} {n:5d}")
    return "\n".join(out)


def human_use(idx: Index, symbols: list[str]) -> str:
    out = []
    for s in symbols:
        if s not in idx.exports:
            out.append(f"{s}：不在任何头文件的导出里（可能是文件内符号）")
            out.append("")
            continue
        out.append(f"{s}")
        out.append(f"    定义于 {', '.join(idx.exports[s])}")
        c = idx.consumers(s)
        out.append(f"    被消费：{', '.join(f'{m}×{n}' for m, n in c.most_common(10)) or '（无）'}")
        own = idx.consumers(s, drop_owners=False)
        inner = {m: n for m, n in own.items() if m in idx.owner_modules(s)}
        if inner:
            out.append(f"    owner 自己内部使用：{', '.join(f'{m}×{n}' for m, n in inner.items())}")
        out.append("")
    return "\n".join(out)


def main() -> int:
    ap = argparse.ArgumentParser(description="跨模块符号流向查询")
    ap.add_argument("cmd", choices=("mods", "syms", "use", "unused"))
    ap.add_argument("args", nargs="*", help="模块名 或 符号名")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    ap.add_argument("--root", default=None, help="仓库根，默认往上找")
    ap.add_argument("--limit", type=int, default=60, help="概览行数上限")
    ap.add_argument("--tests", action="store_true", help="概览里包含测试与第三方")
    a = ap.parse_args()

    root = Path(a.root).resolve() if a.root else find_root(Path.cwd().resolve())
    idx = Index(root)

    if a.cmd == "mods":
        if a.args:
            mod = a.args[0]
            if a.json:
                print(json.dumps({"module": mod, "exports": idx.module_exports(mod),
                                  "consumers": {s: dict(idx.consumers(s))
                                                for s in idx.module_exports(mod)},
                                  "dependencies": dict(idx.dependencies(mod))},
                                 ensure_ascii=False, indent=1))
            else:
                print(human_module(idx, mod))
        else:
            if a.json:
                edges: dict[str, int] = {}
                for sym, owners in idx.exports.items():
                    c = idx.consumers(sym)
                    for o in owners:
                        om = module_of(root, o)      # owners 里存的是头文件路径
                        for cons, n in c.items():
                            key = f"{om}->{cons}"
                            edges[key] = edges.get(key, 0) + n
                print(json.dumps(edges, ensure_ascii=False, indent=1))
            else:
                print(human_mods(idx, a.limit, a.tests))
    elif a.cmd == "unused":
        rows = scan_unused(idx, a.args[0] if a.args else "")
        if a.json:
            print(json.dumps({"zero_reference": [{"symbol": s, "declared_in": h}
                                                 for s, h, _, _ in rows if _ == "zero"],
                              "internal_only": [{"symbol": s, "declared_in": h, "self_uses": n}
                                                for s, h, n, k in rows if k == "internal-only"]},
                             ensure_ascii=False, indent=1))
        else:
            print(human_unused(rows, a.args[0] if a.args else ""))
    elif a.cmd == "syms":
        if not a.args:
            print("用法：query.py syms <模块>")
            return 2
        for s in idx.module_exports(a.args[0]):
            print(s)
    elif a.cmd == "use":
        if not a.args:
            print("用法：query.py use <符号> [符号…]")
            return 2
        if a.json:
            print(json.dumps({s: {"defined_in": idx.exports.get(s, []),
                                  "consumers": dict(idx.consumers(s))} for s in a.args},
                             ensure_ascii=False, indent=1))
        else:
            print(human_use(idx, a.args))
    return 0


if __name__ == "__main__":
    sys.exit(main())
