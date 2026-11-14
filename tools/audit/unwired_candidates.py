#!/usr/bin/env python3
"""未接线实现的候选审计（ad-hoc 审计工具，不属于任何 Gate）。

回答的问题：`include/` 里声明、有 `.c` 定义，但**非测试代码**里没有任何调用者的函数有哪些。

判据（来自多次踩坑后的修正，不要简化成"grep 一下没搜到就是死代码"）：

1. **owner 文件自己的行不算调用者**，但**owner 文件里"谁"调用它很重要**：被同文件里
   一个生产函数调用 = 生产可达（例如 `paging_map` 若被 `paging_map_unlocked` 调用）。
   把整文件排除会把这类误判成死代码。
2. **静态被调用 ≠ 运行时可达**：一个函数可能只被"其进入条件永不成立"的分支调用
   （实例：`wait_registration_win` 只被 `wait_token_propagate` 的 registration 非空分支调用，
   而 `token->registration` 的唯一写入者零生产调用）。本脚本**不做**可达性分析，
   输出的"生产可达"只表示存在非测试调用者；真正的接线判断必须继续追到
   "设置关联字段/置位状态的那一步是谁调的"。
3. **测试设施本身是正常的**：`*_test_backend`、`*_test_reset`、`integration_test_*`、
   `integration_test_case_*` 有非测试文件里的零调用者是**预期**的，它们由 host 测试或
   `src/integration/manifest.c` 的表驱动调用。脚本不把它们和真候选分开，需要人工剔除。
4. **表驱动/回调引用抓不到**：函数指针赋值（如 `x = &f;`）与按名字查表都不算调用。
   报出的候选要再 grep 一次 `&name` 和字符串形式的名字。

如果某一组是 0 或大得离谱，先怀疑过滤条件，而不是相信结果 —— 这份脚本的过滤条件已经错过六次：
(1) 把 owner 文件的整行都当调用者排除；(2) "只有定义行"没先剔除；(3) 漏掉 `unittests/` 与 `hosttests/`；
(4) **宏包装**（`__pmem_validate_pfn` 经 `#ifndef NDEBUG` 的宏在 Debug 构建里活的；
`integration_hook_emit/query` 经 `INTEGRATION_HOOK_*` 宏在生产代码 intr.c/sched.c/emergency_serial.c 里被使用）；
(5) **函数指针表**（`vtd_production_register_read32` 等 4 个经 `.read32 = ...` 赋值进 backend 表）；
(6) 取地址 `&name` 与字符串形式的名字。
对策：任何"零引用"结论都要再做一遍**引用数反查** —— 引用数 > 2（定义+声明）就说明有第三种引用形式，
逐个人工看过再决定，不要把脚本输出直接当选结论。

用法：`python3 tools/audit/unwired_candidates.py [--all]`
"""

import argparse
import collections
import glob
import os
import re

KW = {"if", "while", "return", "for", "switch", "sizeof", "typeof", "static_assert",
      "defined", "offsetof", "container_of"}
# `(?!\*)` 排除函数指针声明：`typedef ret_t (*cb_t)(args);` 会把 ret_t 当成函数名抽出来
# （`lifetime_death_result_t`、`int64_t` 曾被这样误收）。
DECL = re.compile(r"^[a-zA-Z_][a-zA-Z_0-9 \t*]*?\b([a-zA-Z_][a-zA-Z_0-9]*)\s*\((?!\*)", re.M)
TEST_PREFIX = ("unittests/", "hosttests/", "src/integration/")
# 测试设施的命名约定，报为候选时另列一栏，避免和真候选混淆。
TEST_FACILITY = re.compile(r"(_test_|_test$|^integration_test|^integration_smoke)")


def function_at(lines, idx):
    """向上找最近的函数定义行，返回函数名。多行参数的函数定义可能识别不准。"""
    for j in range(idx, -1, -1):
        line = lines[j]
        m = re.match(r"^[a-zA-Z_][a-zA-Z_0-9 \t*]*?\b([a-zA-Z_][a-zA-Z_0-9]*)\s*\(", line)
        if m and not line.rstrip().endswith(";") \
                and not line.lstrip().startswith(("if", "while", "for", "return", "}")):
            return m.group(1)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--all", action="store_true", help="连同测试设施一起列出")
    ap.add_argument("--root", default=".")
    args = ap.parse_args()
    os.chdir(args.root)

    declared = collections.defaultdict(set)
    for path in sorted(glob.glob("include/**/*.h", recursive=True)):
        if "third-party" in path or "third_party" in path:
            continue                      # 第三方库的符号不是 Zero 的实现面
        for m in DECL.finditer(open(path, errors="replace").read()):
            if m.group(1) not in KW:
                declared[m.group(1)].add(path)

    # 汇编里定义的函数（如 `user_copy.S` 的 `arch_copy_from_user_unchecked`）在 .c 里只有调用、
    # 没有定义；不排除它们会把"完全零引用"这一组灌满假阳性。
    # 反向同样要处理：汇编**调用** C 函数（如 `intr.S` 的 `call arch_fatal_ist_entry`）不会出现在
    # 任何 .c 里，只扫 .c 就会把一个中断入口函数当成零引用。
    asm_defined = set()
    asm_calls = set()
    for path in sorted(glob.glob("src/**/*.S", recursive=True)):
        text = open(path, errors="replace").read()
        # `.global` 和 `.globl` 都是合法拼写，而且一行常写多个符号（`lib/lock.S` 就是
        # `.globl a, b, c`）；只认单数形式会漏掉整批汇编定义。
        for m in re.finditer(r"^\s*\.(?:global|globl)\s+(.+)$", text, re.M):
            for name in re.split(r"[,\s]+", m.group(1).strip()):
                if re.fullmatch(r"[a-zA-Z_][a-zA-Z_0-9]*", name):
                    asm_defined.add(name)
        for m in re.finditer(r"^\s*(?:call|jmp|j[a-z]+)\s+([a-zA-Z_][a-zA-Z_0-9]*)", text, re.M):
            asm_calls.add(m.group(1))

    # 必须包含 unittests/ 与 hosttests/：漏掉它们会把"只在 host 测试里被调用"的函数
    # 误报成"零引用"。TEST_PREFIX 负责在分类时把它们与生产调用者区分开。
    sources = sorted(glob.glob("src/**/*.c", recursive=True)
                     + glob.glob("user/**/*.c", recursive=True)
                     + glob.glob("unittests/*.c") + glob.glob("hosttests/*.c"))
    callers = collections.defaultdict(set)
    defined = {}
    cache = {}
    for path in sources:
        text = open(path, errors="replace").read()
        cache[path] = text.split("\n")
        for m in re.finditer(r"\b([a-zA-Z_][a-zA-Z_0-9]*)\s*\(", text):
            name = m.group(1)
            if name in KW:
                continue
            callers[name].add((path, function_at(cache[path], text[:m.start()].count("\n"))))
        for m in DECL.finditer(text):
            if m.group(1) not in KW:
                defined.setdefault(m.group(1), path)

    unreferenced, testonly, reachable, no_owner = [], [], [], []
    for name in sorted(declared):
        owner = defined.get(name)
        # 先剔除定义行自身。不剔的话"只有定义行"会被误判成"有（测试）调用者"，
        # 而真正的"零引用"永远不可能出现 —— 有定义就一定有定义行。
        rest = {(p, f) for (p, f) in callers.get(name, set())
                if not (p == owner and (f is None or f == name))}
        if name in asm_calls:
            rest.add(("(汇编调用)", "asm"))          # 汇编里的 call 也是生产消费者
        if not rest:
            (unreferenced if (name in defined or name in asm_defined) else no_owner).append(name)
            continue
        live = None
        for path, in_func in rest:
            if path.startswith(TEST_PREFIX):
                continue
            live = (path, in_func)
            break
        (reachable if live else testonly).append(name)

    def show(title, names):
        if not args.all:
            names = [n for n in names if not TEST_FACILITY.search(n)]
        print(f"\n##### {title} —— {len(names)} 个 #####")
        for n in names:
            print(f"  {n:56} {defined.get(n, '(无 .c 定义)')}")

    show("零引用（有 .c/.S 定义，但非测试源码里一处都没有）", unreferenced)
    show("仅测试驱动（有测试消费者、无生产调用者；多数是测试策略的正常形态，不是待清理项）", testonly)
    show("无 .c/.S 定义（头内联、类型名或宏，多为误报，人工确认）", no_owner)
    print("\n两组的处置完全不同：零引用组里没有消费者，才可能是死代码；")
    print("仅测试驱动那一组有测试消费者 —— 项目测试策略是直接驱动 production 状态机，")
    print("所以那一组多数是正常形态；只有当它与某个在用流程成对（另一半在用）时才可能是断口。")
    print(f"\n（另有 {len(reachable)} 个有非测试调用者，未列出；--all 只作用于前两组）")
    print("提示：候选仍需 (a) 追运行时可达性、(b) 查 &name / 字符串引用、(c) 剔除测试设施。")


if __name__ == "__main__":
    main()
