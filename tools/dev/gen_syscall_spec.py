#!/usr/bin/env python3
"""从公开头文件和 dispatcher 生成 syscall 功能面与形状速查表。

输出不是手写文档的第二份事实：编号、wrapper 签名、kernel handler 和结构形状都直接从
`include/zero/experimental/*.h` 与 `src/kernel/syscall/syscall.c` 提取。本脚本只做只读
汇总，写出的文件放 output 树（默认 stdout），不要拷回源码树或手工编辑。

用法：
    python3 tools/dev/gen_syscall_spec.py -o output/syscall-spec.md
    python3 tools/dev/gen_syscall_spec.py --json output/syscall-spec.json
    python3 tools/dev/gen_syscall_spec.py --check
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import re
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HEADER_GLOB = os.path.join(REPO_ROOT, "include", "zero", "experimental", "*.h")
DISPATCH_SOURCE = os.path.join(REPO_ROOT, "src", "kernel", "syscall", "syscall.c")
AREA_DOC = os.path.join(REPO_ROOT, "doc", "roadmap", "entry-abi.md")
DOC_GLOBS = [
    os.path.join(REPO_ROOT, "doc", "abi", "experimental", "*.md"),
    os.path.join(REPO_ROOT, "doc", "roadmap", "*.md"),
    os.path.join(REPO_ROOT, "doc", "reference", "*.md"),
]

DEFINE = re.compile(
    r"^#define[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]+"
    r"UINT64_C[ \t]*\([ \t]*(0[xX][0-9a-fA-F]+)[ \t]*\)",
    re.MULTILINE,
)
EPOCH = re.compile(
    r"^#define[ \t]+(ZERO_EXPERIMENTAL_[A-Z0-9_]*EPOCH)[ \t]+"
    r"(?:UINT16_C[ \t]*\([ \t]*([0-9]+)[ \t]*\)|([0-9]+)U?)",
    re.MULTILINE,
)
AREA_ROW = re.compile(
    r"^\|\s*`0x([0-9a-fA-F]{2})`\s*\|\s*`[^`]+`\s*\|\s*([^|]+?)\s*\|"
)
CASE = re.compile(r"^\t\tcase[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]*:", re.MULTILINE)
STRUCT = re.compile(
    r"typedef\s+struct\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{(.*?)\}\s*"
    r"([A-Za-z_][A-Za-z0-9_]*)\s*;",
    re.DOTALL,
)
SIZE_ASSERT = re.compile(
    r"static_assert\s*\(\s*sizeof\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)\s*"
    r"==\s*([A-Za-z_][A-Za-z0-9_]*|[0-9]+)U?\s*,"
)
SIZE_DEFINE = re.compile(
    r"^#define[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]+"
    r"(?:UINT32_C[ \t]*\([ \t]*([0-9]+)[ \t]*\)|([0-9]+)U?)",
    re.MULTILINE,
)
INLINE_FN = re.compile(
    r"static\s+inline\s+(?:__attribute__\s*\(\([^)]*\)\)\s+)?"
    r"([A-Za-z_][A-Za-z0-9_ \t\*]*?)\s+"
    r"([A-Za-z_][A-Za-z0-9_]*)\s*\(([^()]*)\)\s*\{",
    re.DOTALL,
)
CALL_IN_BODY = re.compile(
    r"(?:frame->regs\.rax\s*=|return)\s*([A-Za-z_][A-Za-z0-9_]*)\s*\("
)
ANY_CALL = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)\s*\(")
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.DOTALL)


def _squash(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def _join_continuations(text: str) -> str:
    return text.replace("\\\n", " ")


def collect_areas() -> dict[int, str]:
    names: dict[int, str] = {}
    if os.path.exists(AREA_DOC):
        with open(AREA_DOC, "r", encoding="utf-8") as handle:
            for line in handle:
                match = AREA_ROW.match(line)
                if match:
                    names[int(match.group(1), 16)] = match.group(2).strip()
    return names


def collect_syscalls() -> tuple[list[dict], dict[str, dict], list[str]]:
    errors: list[str] = []
    by_name: dict[str, dict] = {}
    by_value: dict[int, str] = {}
    for path in sorted(glob.glob(HEADER_GLOB)):
        with open(path, "r", encoding="utf-8") as handle:
            text = _join_continuations(handle.read())
        source = os.path.basename(path)
        for name, literal in DEFINE.findall(text):
            if "SYSCALL" not in name:
                continue
            value = int(literal, 16)
            if name in by_name and by_name[name]["value"] != value:
                errors.append(f"定义冲突: {name} 在 {by_name[name]['source']} 与 {source} 中取值不同")
                continue
            if value in by_value and by_value[value] != name:
                errors.append(f"编号冲突: 0x{value:x} 同时属于 {by_value[value]} 与 {name}")
                continue
            entry = {
                "name": name,
                "value": value,
                "number": f"0x{value:08x}",
                "area": (value >> 8) & 0xFF,
                "operation": value & 0xFF,
                "source": source,
                "wrappers": [],
                "handler": None,
            }
            by_name[name] = entry
            by_value[value] = name
    entries = sorted(by_name.values(), key=lambda item: item["value"])
    return entries, by_name, errors


def _split_top_level_args(text: str) -> list[str]:
    parts: list[str] = []
    start = 0
    depth = 0
    for index, char in enumerate(text):
        if char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
        elif char == "," and depth == 0:
            parts.append(text[start:index])
            start = index + 1
    parts.append(text[start:])
    return [_squash(part) for part in parts if _squash(part)]


def _call_args(body: str, function: str) -> list[str] | None:
    index = body.find(function)
    while index >= 0:
        cursor = index + len(function)
        while cursor < len(body) and body[cursor].isspace():
            cursor += 1
        if cursor < len(body) and body[cursor] == "(":
            depth = 1
            cursor += 1
            start = cursor
            while cursor < len(body) and depth:
                if body[cursor] == "(":
                    depth += 1
                elif body[cursor] == ")":
                    depth -= 1
                cursor += 1
            if depth == 0:
                return _split_top_level_args(body[start:cursor - 1])
        index = body.find(function, index + 1)
    return None


def collect_wrappers(by_name: dict[str, dict]) -> tuple[list[str], int]:
    errors: list[str] = []

    def scan(path: str, text: str) -> None:
        source = os.path.basename(path)
        for match in INLINE_FN.finditer(text):
            ret, fn_name, args = match.group(1), match.group(2), match.group(3)
            # 从函数体的开括号开始配平，避免把下一个函数吞进 body。
            depth = 1
            index = match.end()
            while index < len(text) and depth:
                if text[index] == "{":
                    depth += 1
                elif text[index] == "}":
                    depth -= 1
                index += 1
            body = text[match.end():index - 1]
            parts = _call_args(body, "zero_syscall6")
            if not parts:
                continue
            macro = parts[0]
            if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", macro):
                continue
            if macro not in by_name:
                errors.append(f"wrapper {source}:{fn_name} 使用了未知 syscall 宏 {macro}")
                continue
            signature = (
                f"{_squash(ret)} {fn_name}({_squash(args)})"
            )
            call_args = parts[1:]
            while len(call_args) < 6:
                call_args.append("0")
            by_name[macro]["wrappers"].append({
                "name": fn_name,
                "signature": signature,
                "call_args": call_args[:6],
                "source": source,
            })

    for path in sorted(glob.glob(HEADER_GLOB)):
        with open(path, "r", encoding="utf-8") as handle:
            scan(path, handle.read())
    # 有些 wrapper 可能放在非 experimental 的公共头里（目前没有，保持可扩展）。
    for path in sorted(glob.glob(os.path.join(REPO_ROOT, "include", "zero", "*.h"))):
        with open(path, "r", encoding="utf-8") as handle:
            text = handle.read()
        if "zero_syscall6" in text:
            scan(path, text)
    return errors, sum(len(entry["wrappers"]) for entry in by_name.values())


def collect_handlers(by_name: dict[str, dict]) -> tuple[dict[str, str], list[str]]:
    errors: list[str] = []
    with open(DISPATCH_SOURCE, "r", encoding="utf-8") as handle:
        text = handle.read()
    start = text.find("switch(frame->regs.rax)")
    if start < 0:
        return {}, ["找不到 syscall dispatcher 的 switch(frame->regs.rax)"]
    switch_end = text.find("\n\t\tdefault:", start)
    if switch_end < 0:
        switch_end = len(text)
    body = text[start:switch_end]
    matches = list(CASE.finditer(body))
    handlers: dict[str, str] = {}
    for index, match in enumerate(matches):
        macro = match.group(1)
        end = matches[index + 1].start() if index + 1 < len(matches) else len(body)
        case_body = COMMENT.sub(" ", body[match.end():end])
        call = CALL_IN_BODY.search(case_body)
        if call:
            handler = call.group(1)
        else:
            for candidate in ANY_CALL.finditer(case_body):
                name = candidate.group(1)
                if name not in {"if", "switch", "return", "sizeof", "for", "while"}:
                    handler = name
                    break
            else:
                handler = "(inline)"
        if macro not in by_name:
            errors.append(f"dispatcher 的 case {macro} 没有对应的公开宏")
        elif macro in handlers:
            errors.append(f"dispatcher 重复处理 {macro}")
        else:
            handlers[macro] = handler
    for entry in by_name.values():
        entry["handler"] = handlers.get(entry["name"])
        if entry["handler"] is None:
            errors.append(f"公开 syscall {entry['name']} 没有 dispatcher case")
    return handlers, errors


def collect_types() -> tuple[dict[str, list[dict]], dict[str, int]]:
    """按头文件收集 typedef struct 字段和 static_assert 尺寸。"""
    types_by_file: dict[str, list[dict]] = {}
    for path in sorted(glob.glob(HEADER_GLOB)):
        with open(path, "r", encoding="utf-8") as handle:
            text = handle.read()
        sizes: dict[str, int] = {}
        named: dict[str, int] = {}
        for name, wrapped, plain in SIZE_DEFINE.findall(text):
            named[name] = int(wrapped or plain)
        for name, size in SIZE_ASSERT.findall(text):
            if size.isdigit():
                sizes[name] = int(size)
            elif size in named:
                sizes[name] = named[size]
            elif size.startswith("0x"):
                sizes[name] = int(size, 16)
        structs: list[dict] = []
        without_comments = COMMENT.sub(" ", text)
        for match in STRUCT.finditer(without_comments):
            tag, fields_text, alias = match.groups()
            fields = []
            for field in fields_text.split(";"):
                field = _squash(field)
                if field:
                    fields.append(field)
            name = alias or tag
            size = sizes.get(name)
            if size is None and name.upper().endswith("_T"):
                # 常见约定：typedef foo_t 对应 FOO_SIZE 常量。
                size = named.get(name.upper()[:-2] + "_SIZE")
            structs.append({
                "name": name,
                "tag": tag,
                "size": size,
                "fields": fields,
            })
        types_by_file[os.path.basename(path)] = structs
    return types_by_file, {}


def collect_epochs() -> list[dict]:
    epochs = []
    for path in sorted(glob.glob(HEADER_GLOB)):
        with open(path, "r", encoding="utf-8") as handle:
            text = _join_continuations(handle.read())
        source = os.path.basename(path)
        for name, wrapped, plain in EPOCH.findall(text):
            epochs.append({
                "name": name,
                "value": int(wrapped or plain),
                "source": source,
            })
    return sorted(epochs, key=lambda item: (item["source"], item["name"]))


def collect_area_docs(area: dict) -> list[str]:
    """从专题文档中查找与本 area 的公开头文件/宏/名称相关的调用说明。"""
    keys: set[str] = set()
    for op in area["operations"]:
        keys.add(op["source"])
        keys.add(op["name"])
        for wrapper in op["wrappers"]:
            keys.add(wrapper["source"])
    area_name = area["name"]
    docs: list[str] = []
    for path in sorted(path for pattern in DOC_GLOBS for path in glob.glob(pattern)):
        with open(path, "r", encoding="utf-8") as handle:
            text = handle.read()
        head = text[:600]
        if any(key in text for key in keys) or (
            len(area_name) >= 6 and area_name in head
        ):
            docs.append(os.path.relpath(path, REPO_ROOT))
    return docs


def build_model() -> dict:
    area_names = collect_areas()
    entries, by_name, errors = collect_syscalls()
    wrapper_errors, wrapper_count = collect_wrappers(by_name)
    errors.extend(wrapper_errors)
    for entry in entries:
        if not entry["wrappers"]:
            errors.append(
                f"公开 syscall {entry['name']} 没有 public inline wrapper"
            )
    _, handler_errors = collect_handlers(by_name)
    errors.extend(handler_errors)
    types_by_file, _ = collect_types()
    epochs = collect_epochs()
    area_map: dict[int, dict] = {}
    for entry in entries:
        area_id = entry["area"]
        area = area_map.setdefault(area_id, {
            "id": area_id,
            "name": area_names.get(area_id, f"area 0x{area_id:02x}"),
            "band": "public" if area_id < 0x80 else "arch-private",
            "operations": [],
        })
        area["operations"].append(entry)
    for area in area_map.values():
        area["docs"] = collect_area_docs(area)
    return {
        "areas": [area_map[key] for key in sorted(area_map)],
        "syscalls": entries,
        "types": types_by_file,
        "epochs": epochs,
        "errors": errors,
        "stats": {
            "syscalls": len(entries),
            "dispatcher_cases": sum(1 for e in entries if e["handler"] is not None),
            "wrappers": wrapper_count,
            "areas": len(area_map),
            "source_headers": len({e["source"] for e in entries}),
        },
    }


def _fmt_args(signature: str | None) -> str:
    return f"`{signature}`" if signature else "—"


_SYSCALL_REGS = ("rdi", "rsi", "rdx", "r10", "r8", "r9")


def _raw_call(op: dict, args: list[str] | None) -> str:
    values = list(args or [])
    while len(values) < 6:
        values.append("0")
    while len(values) > 1 and values[-1] == "0":
        values.pop()
    registers = "; ".join(
        f"{_SYSCALL_REGS[i]}={values[i]}" for i in range(len(values))
    )
    return f"`rax={op['number']}; {registers}`"


def render_markdown(model: dict) -> str:
    stats = model["stats"]
    lines: list[str] = [
        "# Zero syscall surface（自动生成）",
        "",
        "本文件由 `tools/dev/gen_syscall_spec.py` 从公开头文件、dispatcher 和区域表提取；",
        "改编号、签名或形状请改对应头文件，不要手工编辑这里。",
        "",
        "## 调用约定",
        "",
        "- 用户态优先调用公开 inline wrapper；wrapper 只负责把参数搬到 `zero_syscall6`。",
        "- 原生寄存器 ABI：`rax=syscall 编号`，`rdi/rsi/rdx/r10/r8/r9=arg0..arg5`，返回值在 `rax`；"
        "`rax >= 0` 成功，`rax < 0` 为负 errno。完整规则见 `doc/roadmap/entry-abi.md`。",
        "- descriptor 的 epoch、尺寸和字段布局见本文件形状类型；行为、错误、阻塞和撤销语义见每个 area "
        "列出的调用文档。没有 inline wrapper 的项按寄存器 ABI 直接调用，参数语义以该 area 的文档和 handler 为准。",
        "",
        "## 概况",
        "",
        f"- syscall 宏：{stats['syscalls']} 个（{stats['source_headers']} 个头文件）",
        f"- dispatcher case：{stats['dispatcher_cases']} 个",
        f"- 公开 inline wrapper：{stats['wrappers']} 个",
        f"- 区域：{stats['areas']} 个",
        "",
        "| area | band | 名称 | 数量 | 内容 |",
        "| --- | --- | --- | ---: | --- |",
    ]
    for area in model["areas"]:
        ops = ", ".join(
            f"`0x{op['operation']:02x}` {op['name'].split('SYSCALL_')[-1]}"
            for op in area["operations"]
        )
        lines.append(
            f"| `0x{area['id']:02x}` | {area['band']} | {area['name']} | "
            f"{len(area['operations'])} | {ops} |"
        )
    lines.append("")

    for area in model["areas"]:
        lines.append(f"## area `0x{area['id']:02x}` — {area['name']}")
        lines.append("")
        if area.get("docs"):
            lines.append("### 调用文档")
            lines.append("")
            for doc in area["docs"]:
                lines.append(f"- `{doc}`")
            lines.append("")
        lines.append("| 编号 | 宏 / 操作 | 用户态 wrapper | kernel handler |")
        lines.append("| --- | --- | --- | --- |")
        for op in area["operations"]:
            wrappers = "<br>".join(
                _fmt_args(wrap["signature"]) for wrap in op["wrappers"]
            ) if op["wrappers"] else "—"
            handler = f"`{op['handler']}`" if op["handler"] else "**缺失**"
            lines.append(
                f"| `{op['number']}` | `{op['name']}`<br>op `0x{op['operation']:02x}` | "
                f"{wrappers} | {handler} |"
            )
        lines.append("")

        calls = [
            (op, wrap)
            for op in area["operations"]
            for wrap in op["wrappers"]
        ]
        if calls:
            lines.append("### 原生调用参数（wrapper 到寄存器）")
            lines.append("")
            for op, wrap in calls:
                opname = op["name"].split("SYSCALL_")[-1]
                lines.append(
                    f"- `{op['number']}` `{opname}`：`{wrap['signature']}`"
                )
                lines.append(
                    f"  - {_raw_call(op, wrap.get('call_args'))}"
                )
            lines.append("")

        source_headers = sorted({op["source"] for op in area["operations"]})
        for header in source_headers:
            structs = model["types"].get(header, [])
            if structs:
                lines.append(f"### 形状类型（{header}）")
                lines.append("")
                lines.append("```c")
                for index, struct in enumerate(structs):
                    if index:
                        lines.append("")
                    lines.append(f"typedef struct {struct['tag']} {{")
                    for field in struct["fields"]:
                        lines.append(f"\t{field};")
                    if struct["size"] is not None:
                        size_note = f"{struct['size']} B"
                    else:
                        size_note = "尺寸未标注"
                    lines.append(
                        f"}} {struct['name']}; /* {size_note}; {header} */"
                    )
                lines.append("```")
                lines.append("")
        epochs = [e for e in model["epochs"] if e["source"] in source_headers]
        if epochs:
            lines.append("### 接口纪元")
            lines.append("")
            for epoch in epochs:
                lines.append(f"- `{epoch['name']} = {epoch['value']}`（{epoch['source']}）")
            lines.append("")

    if model["errors"]:
        lines.append("## 一致性问题")
        lines.append("")
        for error in model["errors"]:
            lines.append(f"- {error}")
        lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def render_json(model: dict) -> str:
    return json.dumps(model, ensure_ascii=False, indent=2) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", help="Markdown 输出路径；省略时打印到 stdout")
    parser.add_argument("--json", dest="json_output", help="JSON 输出路径")
    parser.add_argument("--check", action="store_true",
                        help="只做一致性检查并打印统计，不写文件")
    args = parser.parse_args()

    model = build_model()
    stats = model["stats"]
    if args.check:
        print(
            f"syscalls={stats['syscalls']} dispatcher={stats['dispatcher_cases']} "
            f"wrappers={stats['wrappers']} areas={stats['areas']} "
            f"problems={len(model['errors'])}"
        )
        for error in model["errors"]:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1 if model["errors"] else 0

    markdown = render_markdown(model)
    if args.output:
        os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
        with open(args.output, "w", encoding="utf-8") as handle:
            handle.write(markdown)
        print(f"wrote {args.output} ({stats['syscalls']} syscalls, "
              f"{stats['areas']} areas)", file=sys.stderr)
    else:
        sys.stdout.write(markdown)
    if args.json_output:
        os.makedirs(os.path.dirname(os.path.abspath(args.json_output)), exist_ok=True)
        with open(args.json_output, "w", encoding="utf-8") as handle:
            handle.write(render_json(model))
        print(f"wrote {args.json_output}", file=sys.stderr)
    for error in model["errors"]:
        print(f"ERROR: {error}", file=sys.stderr)
    return 1 if model["errors"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
