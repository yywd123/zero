#!/usr/bin/env python3
"""从契约头文件生成 NASM 的系统调用编号与错误码 include。

为什么需要它
------------
nasm 不能包含 C 头文件，所以每个 `.nasm` 原先各自手工 `%define` 编号副本
（`LOCAL_SYSCALL_PROCESS_EXIT 3` 之类），错误码则直接写裸数值
（`cmp rax, -93`、`cmp rax, -32`）。这些副本是第二份事实，而且没有任何编译期
检查：改一次编号或错误码要同步二十多个文件，漏掉一处就是静默的语义错误——
本脚本引入之前就发生过：`EPROTONOSUPPORT` 迁成 `EABIEPOCH` 后，nasm 里比较
`-93` 的两处没有跟着改，integration 测试因此失败。

本脚本把两类事实提取成 nasm 宏：
  - `include/zero/experimental/*.h` 中的 `SYSCALL_*` 编号定义；
  - `include/zero/abi.h` 中 `syscall_error_number` 枚举的错误码。

事实边界
--------
编号与错误码的唯一 owner 仍是那些头文件；本脚本是受控 producer，输出是派生产物，
写进 output 树而不是源码树，因此不与手写 owner 共同定义同一事实。

汇编侧注意
----------
本脚本只统一*数值*，不生成*比较结构*。把一个错误码按语义拆成两个码时（例如
`EPIPE` 拆成 `EOBJCLOSED`/`EPEERDEAD`），容忍链必须写成 `cmp`/`je` 成对：

    cmp rax, -SYSCALL_EOBJCLOSED
    je  .closed
    cmp rax, -SYSCALL_EPEERDEAD
    je  .closed

不能写成两个连续 `cmp` 再跟两个 `je`：第二个 `cmp` 会覆盖标志位，使第一个 `je`
成为死代码，被拆出的第一个码就静默地不再被容忍。本仓已踩过一次——
`production_init.nasm` 的两个 wait-closed 循环把"对端关闭→正常退出 0"的路径
变成了 `.registry_bad` 退出，production smoke 报 `production init fail 68`。

用法
----
    python3 tools/dev/gen_nasm_syscall_inc.py -o output/generated/zero_syscall_numbers.inc
    python3 tools/dev/gen_nasm_syscall_inc.py --check     # 只报统计，不写文件
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SOURCE_GLOB = os.path.join(REPO_ROOT, "include", "zero", "experimental", "*.h")
ERROR_SOURCE = os.path.join(REPO_ROOT, "include", "zero", "abi.h")

HEADER = """\
; 本文件由 tools/dev/gen_nasm_syscall_inc.py 从 include/zero/experimental/*.h 和
; include/zero/abi.h 生成。不要手工编辑，也不要把它拷进源码树：编号与错误码的
; 唯一 owner 是那些头文件。
;
; 用法：%include "zero_syscall_numbers.inc"
"""

# 续行只在宏体内部有意义，拼接后逐条匹配即可。
DEFINE = re.compile(
    r"^#define[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]+UINT64_C[ \t]*\([ \t]*(0[xX][0-9a-fA-F]+)[ \t]*\)",
    re.MULTILINE,
)
# 接口纪元也要生成：nasm fixture 手写 version 字面量就注定在换代时静默失效
# （实测 ring3_smoke 停在 version=1，而 construction 已到 4 → PROCESS_CREATE -EABIEPOCH）。
EPOCH = re.compile(
    r"^#define[ \t]+(ZERO_EXPERIMENTAL_[A-Z0-9_]*EPOCH)[ \t]+"
    r"(?:UINT16_C[ \t]*\([ \t]*([0-9]+)[ \t]*\)|([0-9]+)U?)",
    re.MULTILINE,
)
ERROR_ENUM = re.compile(r"enum\s+syscall_error_number\s*\{(.*?)\}", re.DOTALL)
ERROR_MEMBER = re.compile(
    r"^[ \t]*(SYSCALL_E[A-Z0-9_]*)[ \t]*=[ \t]*(0[xX][0-9a-fA-F]+|[0-9]+)[ \t]*,",
    re.MULTILINE,
)


def _unique(entries: dict[str, tuple[int, str]], name: str, value: int,
            source: str) -> None:
    if name in entries and entries[name][0] != value:
        raise SystemExit(
            f"定义冲突: {name} 在 {entries[name][1]} 与 {source} 中取值不同"
        )
    entries[name] = (value, source)


def collect_numbers() -> list[tuple[str, int, str]]:
    """系统调用编号：(宏名, 数值, 来源文件)，按数值排序。"""

    entries: dict[str, tuple[int, str]] = {}
    for path in sorted(glob.glob(SOURCE_GLOB)):
        with open(path, "r", encoding="utf-8") as handle:
            # 续行拼接：宏体折行时 define 与 UINT64_C 不在同一物理行。
            text = handle.read().replace("\\\n", " ")
        for name, literal in DEFINE.findall(text):
            if "SYSCALL" not in name:
                continue
            _unique(entries, name, int(literal, 16), os.path.basename(path))

    return [(name, value, source) for name, (value, source) in
            sorted(entries.items(), key=lambda item: (item[1][0], item[0]))]


def collect_errors() -> list[tuple[str, int, str]]:
    """错误码：(宏名, 数值, 来源文件)，按数值排序。"""

    with open(ERROR_SOURCE, "r", encoding="utf-8") as handle:
        text = handle.read()
    body = ERROR_ENUM.search(text)
    if not body:
        raise SystemExit(f"{ERROR_SOURCE}: 找不到 syscall_error_number 枚举")

    entries: dict[str, tuple[int, str]] = {}
    for name, literal in ERROR_MEMBER.findall(body.group(1)):
        value = int(literal, 16) if literal.lower().startswith("0x") else int(literal)
        _unique(entries, name, value, os.path.basename(ERROR_SOURCE))

    return [(name, value, source) for name, (value, source) in
            sorted(entries.items(), key=lambda item: (item[1][0], item[0]))]


def collect_epochs() -> list[tuple[str, int, str]]:
    """接口纪元：(宏名, 数值, 来源文件)，按名字排序。"""

    entries: dict[str, tuple[int, str]] = {}
    for path in sorted(glob.glob(SOURCE_GLOB)):
        with open(path, "r", encoding="utf-8") as handle:
            text = handle.read()
        for name, wrapped, plain in EPOCH.findall(text):
            value = int(wrapped or plain)
            _unique(entries, name, value, os.path.basename(path))
    return [(name, value, source) for name, (value, source) in
            sorted(entries.items())]


def _render_section(title: str, entries: list[tuple[str, int, str]],
                    lines: list[str]) -> None:
    lines.append(f"; --- {title} ---")
    lines.append("")
    last_source = None
    for name, value, source in entries:
        if source != last_source:
            lines.append(f"; {source}")
            last_source = source
        lines.append(f"%define {name} 0x{value:x}")
    lines.append("")


def render(numbers: list[tuple[str, int, str]],
           errors: list[tuple[str, int, str]],
           epochs: list[tuple[str, int, str]]) -> str:
    lines = [HEADER, "%ifndef ZERO_SYSCALL_NUMBERS_INC",
             "%define ZERO_SYSCALL_NUMBERS_INC", ""]
    _render_section("系统调用编号", numbers, lines)
    _render_section("错误码（负数形式在调用点书写：cmp rax, -SYSCALL_EXXX）",
                    errors, lines)
    _render_section("接口纪元（descriptor.version 必须用这里，不要写字面量）",
                    epochs, lines)
    lines += ["%endif ; ZERO_SYSCALL_NUMBERS_INC", ""]
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", help="输出路径；省略时配合 --check 只报统计")
    parser.add_argument("--check", action="store_true",
                        help="只打印统计和冲突检查，不写文件")
    arguments = parser.parse_args()

    numbers = collect_numbers()
    errors = collect_errors()
    epochs = collect_epochs()
    if not numbers or not errors or not epochs:
        print("错误: 编号或错误码提取为空", file=sys.stderr)
        return 1

    if arguments.check or not arguments.output:
        print(f"提取到 {len(numbers)} 个系统调用编号"
              f"（{len({source for _, _, source in numbers})} 个头文件）"
              f"、{len(errors)} 个错误码和 {len(epochs)} 个接口纪元")
        return 0

    content = render(numbers, errors, epochs)
    os.makedirs(os.path.dirname(os.path.abspath(arguments.output)), exist_ok=True)
    with open(arguments.output, "w", encoding="utf-8") as handle:
        handle.write(content)
    print(f"  GEN {arguments.output} ({len(numbers)} 个编号, {len(errors)} 个错误码,"
          f" {len(epochs)} 个纪元)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
