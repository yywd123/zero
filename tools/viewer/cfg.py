#!/usr/bin/env python3
"""用 clang 静态分析器 dump 函数级控制流图（CFG），供代码浏览器画图。

为什么用 `debug.DumpCFG` 而不是自己解析源码：
  - 它是 clang 自己的 CFG，边和块都是真的（含短路求值、break/continue 的目标块、
    switch 的多路分支），手写解析 if/while/for 不可能得到同样的东西。
  - 只要该文件在 compile_commands.json 里有编译命令，就能在 ~0.1s 内 dump 出来
    （`-fsyntax-only` + 单文件，不做 codegen）。

已知限制（决定了本模块的形状）：
  - **dump 不带源码行号。** 这里用启发式补：把块里的语句文本拿回函数体源码里搜。
    搜到就给出近似行号，搜不到就留空 —— 前端据此决定该块能不能点击跳转。
  - 语句是 clang 的 AST 输出，含大量 ImplicitCastExpr/LValueToRValue 噪音。只保留
    有意义的那些（赋值、调用、return、声明、控制条件）。
"""

from __future__ import annotations

import json
import os
import re
import shlex
import subprocess
from pathlib import Path

# 函数头：`uint64_t clocksource_ns(void)` / `static int foo(struct x *p)`
FUNC_RE = re.compile(r"^([A-Za-z_][\w \t*]*?)\s+(\*?)([A-Za-z_]\w*)\s*\(.*\)\s*$")
BLOCK_RE = re.compile(r"^\s*\[B(\d+)(?:\s+\((\w+)\))?\]\s*$")
STMT_RE = re.compile(r"^\s+(\d+):\s*(.*)$")
TERM_RE = re.compile(r"^\s+T:\s*(.*)$")
PREDS_RE = re.compile(r"^\s+Preds\s*\((\d+)\):\s*(.*)$")
SUCCS_RE = re.compile(r"^\s+Succs\s*\((\d+)\):\s*(.*)$")

# clang 用来表示"表达式本身"的行。这些单独出现时对读者没有信息量。
_NOISE = (
    "ImplicitCastExpr", "IntegralCast", "LValueToRValue", "FunctionToPointerDecay",
    "ArrayToPointerDecay", "ImplicitCastExpr, ", "NoOp", "CStyleCastExpr",
)


class CfgError(RuntimeError):
    pass


def _compile_args_for(rel_path: str, root: Path | str) -> list[str]:
    """从 compile_commands.json 取该文件的编译参数，并改造成"只做语法分析 + dump CFG"。"""
    root = Path(root)
    db_path = root / "compile_commands.json"
    try:
        db = json.loads(db_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise CfgError(f"读不到 compile_commands.json: {exc}") from exc

    abs_target = str((root / rel_path).resolve())
    entry = None
    for item in db:
        if str(Path(item.get("file", "")).resolve()) == abs_target:
            entry = item
            break
    if entry is None:
        raise CfgError(f"compile_commands.json 里没有 {rel_path}（先跑 make compile-db）")

    raw = entry.get("arguments") or shlex.split(entry.get("command", ""))
    args, skip_next = [], False
    for arg in raw:
        if skip_next:
            skip_next = False
            continue
        if arg in ("-c", "-flto", "-MMD", "-MP"):
            continue
        if arg == "-o":
            skip_next = True
            continue
        if arg.startswith("-o"):
            continue
        args.append(arg)
    if not args:
        raise CfgError("编译参数为空")

    # 换成 clang：DumpCFG 是 clang 自己的分析器
    args[0] = _find_clang()
    args += ["-fsyntax-only", "-Xclang", "-analyze", "-Xclang",
             "-analyzer-checker=debug.DumpCFG"]
    return args


def _find_clang() -> str:
    import shutil

    for name in ("clang-21", "clang-20", "clang-19", "clang-18", "clang",
                 "/usr/lib/llvm-20/bin/clang"):
        found = shutil.which(name) if not os.path.isabs(name) else (
            name if os.path.exists(name) else None)
        if found:
            return found
    raise CfgError("找不到 clang（DumpCFG 需要 clang 而非 gcc）")


_RAW_CACHE: dict[str, str] = {}


def raw_dump(rel_path: str, root: Path | str) -> str:
    """跑一次 clang 拿整个文件的 CFG dump。按文件缓存 —— 同文件的所有函数共用一次调用。"""
    root = Path(root)
    key = str(root / rel_path)
    if key in _RAW_CACHE:
        return _RAW_CACHE[key]
    args = _compile_args_for(rel_path, root)
    proc = subprocess.run(args, cwd=root, capture_output=True, text=True, timeout=180)
    text = (proc.stdout or "") + (proc.stderr or "")
    if proc.returncode != 0 and "DumpCFG" not in text:
        raise CfgError(f"clang 失败（exit {proc.returncode}）: {text.strip()[:400]}")
    _RAW_CACHE[key] = text
    return text


def _is_noise(stmt: str) -> bool:
    """clang 用来表示"表达式本身"的行：`(ImplicitCastExpr, LValueToRValue, uint64_t)`。
    它们不携带读者需要的信息，会淹没真正的语句。括号里可能再嵌括号（函数指针类型），
    所以用贪婪匹配而不是 `[^()]*`。"""
    body = re.sub(r"\[B\d+\.\d+\]", "", stmt).strip()
    if not any(token in body for token in _NOISE):
        return False
    return bool(re.fullmatch(r"\(.*\)", body))


def _expand(expr: str, table: dict[int, str], depth: int = 0) -> str:
    """把 `[B6.2]` 这类引用替换成它指向的那条语句。

    clang 的 CFG 把表达式拆成扁平编号列表：`[B6.2]([B6.5])` 里前者是 `panic_impl`、
    后者是格式串。不展开的话块里全是碎片，读者看不出这个块在做什么。
    深度设上限，避免自引用把展开变成死循环。
    """
    if depth > 3:
        return re.sub(r"\[B\d+\.\d+\]", "…", expr)

    def repl(m: re.Match) -> str:
        inner = table.get(int(m.group(2)))
        if inner is None:
            return "…"
        return _expand(inner, table, depth + 1)

    return re.sub(r"\[B(\d+)\.(\d+)\]", repl, expr)


def _strip_casts(s: str) -> str:
    """删掉内联的 cast 注解，如 `(ImplicitCastExpr, FunctionToPointerDecay, _Bool (*)(uint64_t *))`。

    展开引用后这些注解会嵌进表达式中间。它们内部还带函数指针类型（括号嵌套），
    所以要用括号配平扫描而不是正则的 `[^)]*`。
    """
    out, i, n = [], 0, len(s)
    while i < n:
        if s[i] == "(":
            token = next((t for t in _NOISE if s.startswith(f"({t}", i)), None)
            if token is not None:
                depth, j = 0, i
                while j < n:
                    if s[j] == "(":
                        depth += 1
                    elif s[j] == ")":
                        depth -= 1
                        if depth == 0:
                            break
                    j += 1
                i = j + 1                      # 连同 cast 一起跳过
                continue
        out.append(s[i])
        i += 1
    return "".join(out)


def _tidy(stmt: str) -> str:
    """去掉 cast 注解、压缩空白、把空括号写成 `(…)`、给裸 return 补省略号。"""
    out = _strip_casts(stmt)
    out = re.sub(r"\s+", " ", out).strip()
    out = re.sub(r"\((?:\s*,\s*)*\)", "(…)", out)
    out = re.sub(r"\breturn\s*;", "return …;", out)
    return out


def _keep(stmt: str) -> bool:
    """丢掉展开后仍然"光秃秃"的行：单独标识符、单独操作符、纯字面量、只剩省略号。"""
    s = stmt.strip()
    if not s or _is_noise(s):
        return False
    if re.fullmatch(r"[&*\-+!~%^|<>/=]+", s):
        return False
    if re.fullmatch(r"[A-Za-z_]\w*", s):
        return False
    if re.fullmatch(r"&[A-Za-z_]\w*", s):          # 纯取地址
        return False
    if re.fullmatch(r"-?\d+[uUlL]*", s):
        return False
    if re.fullmatch(r'"[^"]*"', s):
        return False
    if re.fullmatch(r"[(…), ]+", s):
        return False
    return True


def _is_decl(s: str) -> bool:
    """判断是不是变量声明 —— 这类行始终保留（它们是块里最可读的信息）。"""
    return bool(re.match(
        r"^(?:const\s+|static\s+|volatile\s+|register\s+|unsigned\s+|signed\s+|struct\s+\w+\s+|enum\s+\w+\s+|union\s+\w+\s+)*"
        r"[A-Za-z_]\w*(?:\s*\*+)?\s+[A-Za-z_]\w*\s*(?:=|;|\[)", s))


def _block_statements(raw_lines: list[str]) -> list[str]:
    """把一个块的原始语句列表整理成给人看的语句。

    两趟：先建编号表，再逐条展开引用 —— 这样 `[B6.2]([B6.5])` 才能变成
    `panic_impl("...")` 而不是一对空括号。
    """
    table: dict[int, str] = {}
    order: list[int] = []
    for line in raw_lines:
        m = re.match(r"^\s*(\d+):\s*(.*)$", line)
        if m:
            table[int(m.group(1))] = m.group(2)
            order.append(int(m.group(1)))

    kept = []
    for num in order:
        expanded = _tidy(_expand(table[num], table))
        if not _keep(expanded):
            continue
        kept.append(expanded)

    # clang 的表达式列表是渐进构建的：`clocksource_ns(…)`、`… - start`、`… < ns`
    # 是同一个表达式的三段，最后一条才是完整的。所以只保留声明 + 最后一条表达式，
    # 否则一个块会显示成同一件事的三行碎片。
    decls = [s for s in kept if _is_decl(s)]
    exprs = [s for s in kept if not _is_decl(s)]
    return decls + exprs[-1:]


def parse(text: str, func_name: str | None = None) -> dict:
    """把 dump 文本解析成 {函数名: {blocks, entry, exit}}。给定 func_name 时只留它。"""
    funcs: dict[str, dict] = {}
    cur_func = None
    cur_block = None
    pending: dict | None = None      # 正在收集 Preds/Succs 的块

    def flush_block():
        nonlocal cur_block, pending
        if cur_block is not None and cur_func is not None:
            raw = cur_block.pop("raw", [])
            table = {int(mm.group(1)): mm.group(2)
                     for mm in (re.match(r"^(\d+):\s*(.*)$", r) for r in raw) if mm}
            cur_block["stmts"] = _block_statements(raw)
            if cur_block.get("term_raw"):
                cur_block["term"] = _tidy(_expand(cur_block.pop("term_raw"), table))
            else:
                cur_block["term"] = ""
            cur_func["blocks"].append(cur_block)
        cur_block = None
        pending = None

    for line in text.split("\n"):
        if not line.strip():
            continue

        m = SUCCS_RE.match(line)
        if m and pending is not None:
            pending["succs"] = [int(x) for x in re.findall(r"B(\d+)", m.group(2))]
            continue
        m = PREDS_RE.match(line)
        if m and pending is not None:
            pending["preds"] = [int(x) for x in re.findall(r"B(\d+)", m.group(2))]
            continue

        m = BLOCK_RE.match(line)
        if m and cur_func is not None:
            flush_block()
            cur_block = {"id": int(m.group(1)), "tag": m.group(2) or "",
                         "raw": [], "stmts": [], "preds": [], "succs": [], "term": ""}
            pending = cur_block
            continue

        m = TERM_RE.match(line)
        if m and cur_block is not None:
            cur_block["term_raw"] = m.group(1)
            continue

        m = STMT_RE.match(line)
        if m and cur_block is not None:
            cur_block["raw"].append(f"{m.group(1)}: {m.group(2)}")
            continue

        # 函数头：既不是块也不是语句，且看起来像声明
        if cur_func is not None:
            m = FUNC_RE.match(line)
            if m:
                flush_block()
                name = m.group(3)
                cur_func = funcs.setdefault(name, {"name": name, "blocks": []})
                continue
        else:
            m = FUNC_RE.match(line)
            if m:
                name = m.group(3)
                cur_func = funcs.setdefault(name, {"name": name, "blocks": []})
                continue

    flush_block()

    for fn in funcs.values():
        blocks = fn["blocks"]
        fn["entry"] = next((b["id"] for b in blocks if b["tag"] == "ENTRY"), None)
        fn["exit"] = next((b["id"] for b in blocks if b["tag"] == "EXIT"), None)

    if func_name:
        if func_name not in funcs:
            return {}
        return {func_name: funcs[func_name]}
    return funcs


def function_span(rel_path: str, func_name: str, root: Path | str) -> tuple[int, int] | None:
    """粗略定位函数定义的行范围（1-based，闭区间），用于把 CFG 的语句映射回行号。

    用花括号配平扫描，从 `name(` 后面第一个 `{` 开始。找不到返回 None。
    """
    try:
        lines = (Path(root) / rel_path).read_text(encoding="utf-8").split("\n")
    except OSError:
        return None
    head = re.compile(rf"\b{re.escape(func_name)}\s*\(")
    for start, line in enumerate(lines):
        if not head.search(line):
            continue
        depth, seen = 0, False
        for idx in range(start, min(start + 2000, len(lines))):
            depth += lines[idx].count("{") - lines[idx].count("}")
            if "{" in lines[idx]:
                seen = True
            if seen and depth <= 0:
                return start + 1, idx + 1
    return None


def locate_lines(rel_path: str, func_name: str, blocks: list[dict], root: Path | str) -> None:
    """给每个块补一个近似行号（就地修改）：在函数体范围内搜该块第一条有信息量的语句。

    dump 本身不带行号，所以这是启发式。宁可留空也不要给错的 —— 前端只在有行号时
    让块可点击。搜索按"从函数开头顺序推进"做，避免多处相同文本总是命中第一处。
    """
    root = Path(root)
    span = function_span(rel_path, func_name, root)
    if span is None:
        return
    try:
        lines = (root / rel_path).read_text(encoding="utf-8").split("\n")
    except OSError:
        return
    lo, hi = span
    cursor = lo - 1

    # clang 会展开宏和 builtin（`atomic_load` 在 CFG 里成了 `__atomic_load_n`），
    # 所以不能只拿最长标识符去搜 —— 要按长度依次试，直到某个键真的出现在源码里。
    for block in blocks:
        block["line"] = None
        for stmt in block["stmts"]:
            keys = sorted(set(re.findall(r"[A-Za-z_]\w{3,}", stmt)),
                          key=len, reverse=True)
            found = None
            for key in keys:
                for idx in range(cursor, hi):           # 先按顺序推进
                    if key in lines[idx]:
                        found = idx
                        break
                if found is None:                        # 再回退到整个函数范围
                    for idx in range(lo - 1, hi):
                        if key in lines[idx]:
                            found = idx
                            break
                if found is not None:
                    break
            if found is not None:
                block["line"] = found + 1
                cursor = found
                break


def cfg_for(rel_path: str, func_name: str, root: Path | str) -> dict:
    """对外入口：给出某文件某函数的 CFG（块 + 边 + 近似行号）。"""
    root = Path(root)
    text = raw_dump(rel_path, root)
    parsed = parse(text, func_name)
    if not parsed:
        raise CfgError(f"dump 里没有函数 {func_name}（可能是宏展开出来的，或在头文件里）")
    fn = parsed[func_name]
    locate_lines(rel_path, func_name, fn["blocks"], root)
    fn["blocks"].sort(key=lambda b: b["id"])
    return fn
