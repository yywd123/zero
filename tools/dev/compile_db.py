#!/usr/bin/env python3
"""从 Makefile 生成 compile_commands.json（供 clang AST / 静态分析使用）。

为什么不用 intercept-build：
  - 它不在所有发行版的 PATH 里，且命名不统一（Ubuntu 只暴露带版本后缀的
    `/usr/bin/intercept-build-20`，无后缀版本藏在 `/usr/lib/llvm-20/bin/` 且不注册 alternatives）。
  - 本脚本只依赖 make 和 python3。

做法：`make -B -n` 让 make 打印（不执行）全部编译命令，这些命令行里的变量已被 make 完全展开，
      再按 `-o <目标>.c.o ... <源>.c` 的形状把它还原成编译数据库条目。

与 intercept-build 的差异：本脚本保留 `-MMD -MP`（intercept-build 会去掉）。
这两个选项只影响依赖文件生成，对 clang 做 AST 分析无影响。

用法：
    python3 tools/dev/compile_db.py                    # 写到 compile_commands.json
    python3 tools/dev/compile_db.py -o /tmp/cc.json    # 写到指定路径
    python3 tools/dev/compile_db.py --check            # 只报统计，不写文件
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import subprocess
import sys

COMPILERS = ("cc", "gcc", "clang", "clang-18", "clang-19", "clang-20", "clang-21")


def collect(repo_root: str) -> list[dict]:
    """跑 `make -B -n` 并解析出编译数据库条目。"""
    proc = subprocess.run(
        ["make", "-B", "-n"],
        cwd=repo_root,
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0 and not proc.stdout:
        raise SystemExit(f"make -B -n 失败（exit={proc.returncode}）:\n{proc.stderr[:2000]}")

    entries: list[dict] = []
    for line in proc.stdout.splitlines():
        stripped = line.strip()
        # 只看真正的编译命令行：以编译器名开头、含 `-o`、且产出 .c.o
        if not stripped or stripped.split()[0] not in COMPILERS:
            continue
        if "-o " not in line:
            continue
        try:
            argv = shlex.split(stripped)
        except ValueError:
            continue
        try:
            oi = argv.index("-o")
        except ValueError:
            continue
        if oi + 1 >= len(argv):
            continue
        obj, src = argv[oi + 1], argv[-1]
        if not obj.endswith(".c.o") or not src.endswith(".c"):
            continue

        # 去掉 `-o <obj>`（clang 工具链自己决定输出）；源文件保留在末尾
        args = [a for i, a in enumerate(argv) if i not in (oi, oi + 1)]
        entries.append(
            {
                "directory": repo_root,
                "file": os.path.join(repo_root, src) if not os.path.isabs(src) else src,
                "arguments": args,
            }
        )
    return entries


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--output", default="compile_commands.json", help="输出路径")
    ap.add_argument("--repo", default=None, help="仓库根目录（默认脚本上溯两级）")
    ap.add_argument("--check", action="store_true", help="只打印统计，不写文件")
    ns = ap.parse_args()

    repo_root = ns.repo or os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    entries = collect(repo_root)

    if not entries:
        print("没有解析到任何编译条目 —— make -B -n 的输出形状可能变了，请检查。", file=sys.stderr)
        return 1

    if ns.check:
        print(f"解析到 {len(entries)} 个翻译单元")
        for e in entries[:5]:
            print("  ", os.path.relpath(e["file"], repo_root))
        return 0

    out = ns.output if os.path.isabs(ns.output) else os.path.join(repo_root, ns.output)
    with open(out, "w") as f:
        json.dump(entries, f, indent=1)
    print(f"写出 {len(entries)} 个翻译单元 → {out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
