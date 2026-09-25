#!/usr/bin/env python3
"""Zero 代码浏览器后端 —— 用 clangd 的 LSP 回答"这个符号从哪来、到哪去"。

设计要点：
  - 不实现任何 C 分析逻辑，全部委托给 clangd（它需要 compile_commands.json，
    由 `make compile-db` 生成）。
  - 单进程 clangd，串行请求；同一个文件只 didOpen 一次。
  - 只依赖 python3 标准库 + clangd（不引入 flask 之类）。

启动：
    python3 tools/viewer/server.py --port 8377
    然后打开 http://127.0.0.1:8377/

API：
    GET /api/tree                          模块 → 文件 的树（quick navigator 的数据）
    GET /api/file?path=<相对路径>           文件内容 + 语言
    GET /api/trace?path=&line=&col=        核心：definition / references / 调用层次
    GET /api/symbols?q=&limit=             全局符号搜索（clangd workspace/symbol）
    GET /api/search?q=&limit=&regex=       全文搜索（grep 风格，扫仓库内已知源文件）
    GET /api/cfg?path=                     该文件里 clang CFG 能 dump 出的函数名列表
    GET /api/cfg?path=&func=               该函数的控制流图（块 + 边 + 近似行号）
记录（line/col 均为 1-based，内部转 LSP 的 0-based）。
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import cfg as cfgmod
from pathlib import Path

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
WEB_ROOT = os.path.join(os.path.dirname(__file__), "web")

# clangd 的可执行名在不同发行版不同，按可用性依次探测。
CLANGD_CANDIDATES = [
    "clangd", "clangd-21", "clangd-20", "clangd-19", "clangd-18",
    "/usr/lib/llvm-20/bin/clangd",
]


def find_clangd() -> str:
    import shutil

    for name in CLANGD_CANDIDATES:
        found = shutil.which(name) if not os.path.isabs(name) else (name if os.path.exists(name) else None)
        if found:
            return found
    raise SystemExit(
        "找不到 clangd。安装 clang-tools（Ubuntu: apt install clang-tools-20）。\n"
        f"尝试过: {', '.join(CLANGD_CANDIDATES)}"
    )


class LspClient:
    """极简 LSP 客户端：只做我们需要的四个请求。"""

    def __init__(self, clangd: str, root: str):
        self.root = root
        self.proc = subprocess.Popen(
            [clangd, f"--compile-commands-dir={root}", "--background-index", "--log=error"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            cwd=root,
        )
        self.lock = threading.Lock()
        self._next_id = 0
        self.opened: dict[str, int] = {}
        self.index_ready = False
        self._initialize()

    # ── 传输层 ────────────────────────────────────────────────
    def _send(self, payload: dict) -> None:
        body = json.dumps(payload).encode()
        self.proc.stdin.write(f"Content-Length: {len(body)}\r\n\r\n".encode())
        self.proc.stdin.write(body)
        self.proc.stdin.flush()

    def _recv(self) -> dict | None:
        length = None
        while True:
            line = self.proc.stdout.readline()
            if not line:
                return None
            text = line.decode(errors="replace")
            if text in ("\r\n", "\n"):
                break
            if text.lower().startswith("content-length:"):
                length = int(text.split(":", 1)[1])
        if length is None:
            return None
        return json.loads(self.proc.stdout.read(length))

    def _request(self, method: str, params: dict) -> object:
        self._next_id += 1
        rid = self._next_id
        self._send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
        while True:
            msg = self._recv()
            if msg is None:
                raise RuntimeError("clangd 提前退出")
            if msg.get("id") == rid:
                if "error" in msg:
                    raise RuntimeError(f"clangd 报错: {msg['error']}")
                return msg.get("result")

    def _initialize(self) -> None:
        self._request("initialize", {
            "processId": os.getpid(),
            "rootUri": "file://" + self.root,
            "capabilities": {"textDocument": {"callHierarchy": {"dynamicRegistration": True}}},
        })
        self._send({"jsonrpc": "2.0", "method": "initialized", "params": {}})

    # ── 文档管理 ──────────────────────────────────────────────
    def open(self, rel_path: str) -> str:
        """确保 clangd 打开了这个文件，返回 uri。"""
        abs_path = os.path.join(self.root, rel_path)
        uri = "file://" + abs_path
        if uri not in self.opened:
            with open(abs_path, encoding="utf-8") as f:
                text = f.read()
            self._send({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {
                "textDocument": {"uri": uri, "languageId": "c", "version": 1, "text": text}}})
            self.opened[uri] = 1
        return uri

    def warm_index(self, timeout: float = 600.0) -> None:
        """后台预热：打开几个真实 TU，让 clangd 建索引。

        为什么需要：背景索引是异步的，未就绪时 textDocument/definition 只返回头文件
        里的声明，看起来像"找不到真实定义"。而且 clangd 要先 didOpen 才会索引对应 TU，
        光等是不够的（实测：只 didOpen 一个文件后 40 秒即可查询）。
        这个函数跑在后台线程，不阻塞服务启动。
        """
        files, probe = self._probe_files()
        print(f"[预热] 样本 {len(files)} 个文件，探针符号 = {probe!r}", flush=True)
        for rel in files:
            try:
                self.open(rel)
            except Exception:
                pass
        if not probe:
            self.index_ready = True
            return
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                syms = self._request("workspace/symbol", {"query": probe}) or []
            except Exception:
                syms = []
            if any(s.get("name") == probe for s in syms):
                self.index_ready = True
                print("[预热] 索引就绪", flush=True)
                return
            time.sleep(5)

    def _probe_files(self, limit: int = 4) -> tuple[list[str], str | None]:
        """挑几个 .c 当预热样本，并给出其中一个函数名做探针。"""
        try:
            with open(os.path.join(self.root, "compile_commands.json"), encoding="utf-8") as f:
                db = json.load(f)
        except (OSError, ValueError):
            return [], None
        picked, probe = [], None
        for entry in db:
            path = entry.get("file", "")
            if not path.endswith(".c"):
                continue
            rel = os.path.relpath(path, self.root)
            try:
                text = open(path, encoding="utf-8").read()
            except OSError:
                continue
            m = re.search(r"^[A-Za-z][\w \t*]*?\b([a-z][a-z0-9_]{5,})\s*\([^;{}]*\)\s*\{", text, re.M)
            # 排除 __attribute__ / __asm__ 这类编译器关键字：它们不是函数，
            # workspace/symbol 永远查不到，会把预热卡死（实际踩过）。
            if m and not m.group(1).startswith("_") and not probe:
                probe = m.group(1)
                picked.append(rel)
            elif len(picked) < limit:
                picked.append(rel)
            if len(picked) >= limit and probe:
                break
        return picked, probe

    # ── 真正的查询 ────────────────────────────────────────────
    # LSP SymbolKind → 给前端显示的短标签
    KINDS = {
        5: "class", 6: "method", 7: "property", 8: "field", 10: "enum",
        11: "interface", 12: "func", 13: "var", 14: "const", 22: "enum",
        23: "struct", 24: "event", 25: "op", 26: "type",
    }

    def symbols(self, query: str, limit: int = 100) -> list[dict]:
        """全局符号搜索。clangd 的 workspace/symbol 就是这件事，不需要自己实现。"""
        with self.lock:
            raw = self._request("workspace/symbol", {"query": query}) or []
        out = []
        for s in raw[:limit]:
            loc = s.get("location") or {}
            uri = loc.get("uri", "")
            rng = loc.get("range") or {}
            start = rng.get("start", {})
            out.append({
                "name": s.get("name", ""),
                "kind": s.get("kind", 0),
                "kind_label": self.KINDS.get(s.get("kind", 0), "sym"),
                "container": s.get("containerName") or "",
                "path": self._rel(uri),
                "line": start.get("line", 0) + 1,
                "col": start.get("character", 0) + 1,
            })
        return out

    def trace(self, rel_path: str, line_1based: int, col_1based: int) -> dict:
        """给定位置，返回定义 / 引用 / 调用层次。行列对外都是 1-based。"""
        with self.lock:
            uri = self.open(rel_path)
            pos = {"line": line_1based - 1, "character": col_1based - 1}
            doc = {"uri": uri}

            raw_def = self._request("textDocument/definition",
                                    {"textDocument": doc, "position": pos}) or []
            raw_ref = self._request("textDocument/references",
                                    {"textDocument": doc, "position": pos,
                                     "context": {"includeDeclaration": True}}) or []
            raw_hier = self._request("textDocument/prepareCallHierarchy",
                                     {"textDocument": doc, "position": pos}) or []

            item = raw_hier[0] if raw_hier else None
            incoming = outgoing = []
            if item:
                incoming = self._request("callHierarchy/incomingCalls", {"item": item}) or []
                outgoing = self._request("callHierarchy/outgoingCalls", {"item": item}) or []

            symbol_name = self._symbol_name(rel_path, line_1based, col_1based, item, raw_def)
            visible = [self._loc(d, "visible") for d in raw_def]
            defs = self._find_definitions(symbol_name, visible)

            return {
                "index_ready": self.index_ready,
                "symbol": {
                    "name": symbol_name,
                    "detail": item.get("detail") if item else None,
                    "kind": item.get("kind") if item else None,
                    "raw": item.get("name") if item else None,
                },
                # 定义：跨 TU 搜索的结果，标注哪一条是真定义（带函数体）
                "definition": defs,
                "visible_declaration": visible,
                "references": [self._loc(r) for r in raw_ref],
                "incoming": [self._call(c, "from") for c in incoming],
                "outgoing": [self._call(c, "to") for c in outgoing],
            }

    def _symbol_name(self, rel_path, line, col, item, raw_def) -> str | None:
        """取到我们要查的标识符名。优先用光标处的词，其次 call hierarchy。"""
        try:
            text = open(os.path.join(self.root, rel_path), encoding="utf-8").read().split("\n")[line - 1]
        except (OSError, IndexError):
            text = ""
        c = col - 1
        if 0 <= c < len(text):
            i = c
            while i > 0 and (text[i - 1].isalnum() or text[i - 1] == "_"):
                i -= 1
            j = c
            while j < len(text) and (text[j].isalnum() or text[j] == "_"):
                j += 1
            if j > i:
                return text[i:j]
        if item and item.get("name"):
            return re.sub(r"^.*?\b([A-Za-z_]\w*)\s*\(.*$", r"\1", item["name"])
        return None

    def _find_definitions(self, name: str | None, visible: list[dict]) -> list[dict]:
        """跨 TU 找定义：workspace/symbol 按名字搜全库，再用目标行内容区分声明与定义。"""
        out = list(visible)
        if not name or len(name) < 2:
            for d in out:
                d["is_definition"] = False
            return out
        try:
            syms = self._request("workspace/symbol", {"query": name}) or []
        except Exception:
            syms = []
        seen = {(d["path"], d["line"]) for d in out}
        for s in syms:
            if s.get("name") != name:
                continue
            loc = s.get("location") or {}
            d = self._loc(loc, "index")
            if (d["path"], d["line"]) in seen:
                continue
            seen.add((d["path"], d["line"]))
            out.append(d)
        for d in out:
            d["is_definition"] = self._has_body(d)
        # 有函数体的排前面
        out.sort(key=lambda d: (not d["is_definition"], d["path"]))
        return out

    def _has_body(self, loc: dict) -> bool:
        """读符号所在行，判断这是声明（以 ; 收尾）还是定义（有 { 或下一行有 {）。"""
        try:
            lines = open(os.path.join(self.root, loc["path"]), encoding="utf-8").read().split("\n")
        except OSError:
            return False
        for k in range(loc["line"] - 1, min(loc["line"] + 2, len(lines))):
            line = lines[k]
            if "{" in line and "}" not in line:
                return True
            if line.rstrip().endswith(";"):
                return False
        return False

    def _loc(self, loc: dict, source: str = "lsp") -> dict:
        uri = loc.get("uri") or (loc.get("targetUri") or "")
        rng = loc.get("range") or loc.get("targetRange") or {}
        start = rng.get("start", {})
        rel = self._rel(uri)
        line = start.get("line", 0) + 1
        return {
            "path": rel,
            "line": line,
            "col": start.get("character", 0) + 1,
            "source": source,
            # 带上这一行的源码，侧栏才能在引用点旁边显示片段，
            # 否则读者只看到一堆 "文件:行:列"，无法判断哪条是他要找的
            "text": line_text(rel, line),
        }

    def _call(self, call: dict, key: str) -> dict:
        target = call.get(key) or {}
        uri = target.get("uri", "")
        rng = (call.get("fromRanges") or [{}])[0] if key == "from" else (target.get("range") or {})
        start = rng.get("start", {})
        return {
            "path": self._rel(uri),
            "line": start.get("line", 0) + 1,
            "name": target.get("name", ""),
        }

    def _rel(self, uri: str) -> str:
        p = urllib.parse.unquote(uri.replace("file://", ""))
        return os.path.relpath(p, self.root) if p else ""


def resolve_include(current_rel: str, target: str, quoted: bool) -> str | None:
    """把一个 #include 目标解析成仓库内的相对路径。按 C 的搜索顺序近似。"""
    here = os.path.dirname(current_rel)
    candidates = []
    if quoted:
        candidates.append(os.path.join(here, target))          # 引号：先当前目录
    candidates.append(os.path.join("include", target))         # 再 include/
    candidates.append(os.path.join("include", "arch", "x86_64", target))
    candidates.append(os.path.join("include", "zero", target))
    candidates.append(os.path.join("src", target))
    if not quoted:
        candidates.insert(0, os.path.join("include", target))
    for c in candidates:
        norm = os.path.normpath(c)
        if os.path.isfile(os.path.join(REPO_ROOT, norm)):
            return norm
    return None


# ── 模块导航树 ────────────────────────────────────────────────
_TREE_CACHE: list[dict] | None = None

# 源码行缓存。一个高引用符号（如 kobject_t 的 161 个引用）会在十几个文件里取行，
# 每次都读盘不划算；trace 是按文件成批取行的，缓存命中率很高。
_LINE_CACHE: dict[str, list[str]] = {}


def file_lines(rel_path: str, root=None) -> list[str]:
    """读一个仓库相对路径的源码行（按文件缓存，读不到就返回空列表）。"""
    if rel_path not in _LINE_CACHE:
        try:
            # REPO_ROOT 是 str（下面很多地方按 str 用），这里显式转 Path
            base = Path(root) if root is not None else Path(REPO_ROOT)
            _LINE_CACHE[rel_path] = (base / rel_path).read_text(
                encoding="utf-8", errors="replace").split("\n")
        except OSError:
            _LINE_CACHE[rel_path] = []
    return _LINE_CACHE[rel_path]


def line_text(rel_path: str, line: int, limit: int = 160) -> str:
    """取某行的源码文本，压掉缩进、截断到 limit —— 侧栏里每条引用只配一小段。"""
    lines = file_lines(rel_path)
    if not rel_path or not (1 <= line <= len(lines)):
        return ""
    return lines[line - 1].strip()[:limit]


def build_tree(use_cache: bool = True) -> list[dict]:
    """按 src/ 下的一级模块目录聚合。

    结果被缓存：全文搜索每个请求都要用它，而 os.walk 整个仓库不便宜。
    文件增删后需重启服务（这是调试工具，不做热重载）。
    """
    global _TREE_CACHE
    if use_cache and _TREE_CACHE is not None:
        return _TREE_CACHE
    modules: dict[str, list[dict]] = {}
    for base in ("src", "include", "user", "unittests", "tools"):
        top = os.path.join(REPO_ROOT, base)
        if not os.path.isdir(top):
            continue
        for dirpath, _dirnames, filenames in os.walk(top):
            if "/third-party/" in dirpath or dirpath.endswith("/third-party"):
                continue
            for fn in filenames:
                if not fn.endswith((".c", ".h", ".S", ".py", ".md")):
                    continue
                rel = os.path.relpath(os.path.join(dirpath, fn), REPO_ROOT)
                parts = rel.split(os.sep)
                mod = os.sep.join(parts[:2]) if len(parts) > 2 else base
                modules.setdefault(mod, []).append({"path": rel, "name": fn})
    result = [
        {"module": k, "files": sorted(v, key=lambda x: x["path"])}
        for k, v in sorted(modules.items())
    ]
    _TREE_CACHE = result
    return result


# ── 全文搜索 ──────────────────────────────────────────────────
SEARCHABLE_SUFFIXES = (".c", ".h", ".S", ".py", ".md")
SEARCH_MAX_FILE_BYTES = 1024 * 1024


def search_text(query: str, limit: int = 200, use_regex: bool = False) -> dict:
    """grep 风格全文搜索，只扫 build_tree() 已知的文件（因此天然跳过 third-party）。"""
    if not query or len(query) < 2:
        return {"hits": [], "truncated": False}
    try:
        pattern = re.compile(query if use_regex else re.escape(query))
    except re.error as exc:
        return {"error": f"正则无效: {exc}"}

    hits: list[dict] = []
    for module in build_tree():
        for entry in module["files"]:
            rel = entry["path"]
            if not rel.endswith(SEARCHABLE_SUFFIXES):
                continue
            abs_path = os.path.join(REPO_ROOT, rel)
            try:
                if os.path.getsize(abs_path) > SEARCH_MAX_FILE_BYTES:
                    continue
                with open(abs_path, encoding="utf-8", errors="replace") as fh:
                    for lineno, line in enumerate(fh, start=1):
                        match = pattern.search(line)
                        if match:
                            hits.append({
                                "path": rel, "line": lineno, "col": match.start() + 1,
                                "text": line.rstrip("\n")[:200],
                            })
                            if len(hits) >= limit:
                                return {"hits": hits, "truncated": True}
            except OSError:
                continue
    return {"hits": hits, "truncated": False}


# ── HTTP ─────────────────────────────────────────────────────
class Handler(BaseHTTPRequestHandler):
    client: LspClient = None  # 由 main 注入

    def log_message(self, fmt, *args):  # 安静点
        pass

    def _json(self, obj, code=200):
        body = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _file(self, path, ctype):
        try:
            with open(path, "rb") as f:
                body = f.read()
        except OSError:
            self._json({"error": "not found"}, 404)
            return
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(parsed.query)

        if parsed.path in ("/", "/index.html"):
            return self._file(os.path.join(WEB_ROOT, "index.html"), "text/html; charset=utf-8")
        if parsed.path.startswith("/static/"):
            name = parsed.path[len("/static/"):]
            ctype = {"js": "application/javascript", "css": "text/css"}.get(name.rsplit(".", 1)[-1], "text/plain")
            return self._file(os.path.join(WEB_ROOT, name), ctype + "; charset=utf-8")

        if parsed.path == "/api/tree":
            return self._json(build_tree())

        if parsed.path == "/api/file":
            rel = (q.get("path") or [""])[0]
            target = os.path.realpath(os.path.join(REPO_ROOT, rel))
            if not target.startswith(os.path.realpath(REPO_ROOT)):
                return self._json({"error": "越界"}, 400)
            try:
                with open(target, encoding="utf-8") as f:
                    text = f.read()
            except OSError as e:
                return self._json({"error": str(e)}, 404)
            # 附带 #include 解析结果：行号 → 仓库内目标路径（解不出来的为 null）
            includes = {}
            for idx, line in enumerate(text.split("\n"), start=1):
                m = re.match(r'\s*#\s*include\s*([<"])([^>"]+)[>"]', line)
                if m:
                    resolved = resolve_include(rel, m.group(2), quoted=(m.group(1) == '"'))
                    includes[str(idx)] = resolved
            return self._json({"path": rel, "text": text, "lines": text.count("\n") + 1,
                               "includes": includes})

        if parsed.path == "/api/symbols":
            qv = (q.get("q") or [""])[0].strip()
            if len(qv) < 2:
                return self._json({"symbols": []})
            limit = min(int((q.get("limit") or ["100"])[0]), 500)
            try:
                return self._json({"symbols": self.client.symbols(qv, limit)})
            except Exception as e:  # noqa: BLE001 - 调试期直接回传
                return self._json({"error": str(e)}, 500)

        if parsed.path == "/api/search":
            qv = (q.get("q") or [""])[0]
            limit = min(int((q.get("limit") or ["200"])[0]), 2000)
            use_regex = (q.get("regex") or ["0"])[0] == "1"
            return self._json(search_text(qv, limit, use_regex))

        if parsed.path == "/api/cfg":
            rel = (q.get("path") or [""])[0]
            if not rel:
                return self._json({"error": "缺少 path"}, 400)
            func = (q.get("func") or [""])[0]
            try:
                if not func:
                    # 不带 func：列出该文件里能 dump 出 CFG 的函数
                    text = cfgmod.raw_dump(rel, REPO_ROOT)
                    names = sorted(cfgmod.parse(text).keys())
                    return self._json({"functions": names})
                return self._json(cfgmod.cfg_for(rel, func, REPO_ROOT))
            except cfgmod.CfgError as e:
                return self._json({"error": str(e)}, 400)
            except Exception as e:  # noqa: BLE001
                return self._json({"error": f"{type(e).__name__}: {e}"}, 500)

        if parsed.path == "/api/trace":
            rel = (q.get("path") or [""])[0]
            line = int((q.get("line") or ["1"])[0])
            col = int((q.get("col") or ["1"])[0])
            try:
                return self._json(self.client.trace(rel, line, col))
            except Exception as e:  # noqa: BLE001 - 调试期直接回传
                return self._json({"error": str(e)}, 500)

        self._json({"error": "unknown endpoint"}, 404)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8377)
    ap.add_argument("--host", default="127.0.0.1")
    ns = ap.parse_args()

    clangd = find_clangd()
    print(f"clangd: {clangd}")
    if not os.path.exists(os.path.join(REPO_ROOT, "compile_commands.json")):
        print("缺少 compile_commands.json —— 先跑 `make compile-db`（或 python3 tools/dev/compile_db.py）", file=sys.stderr)
        return 1

    Handler.client = LspClient(clangd, REPO_ROOT)
    threading.Thread(target=Handler.client.warm_index, daemon=True).start()
    srv = ThreadingHTTPServer((ns.host, ns.port), Handler)
    print(f"代码浏览器: http://{ns.host}:{ns.port}/")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        Handler.client.proc.terminate()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
