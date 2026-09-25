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
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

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
            [clangd, f"--compile-commands-dir={root}", f"--background-index=0", "--log=error"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            cwd=root,
        )
        self.lock = threading.Lock()
        self._next_id = 0
        self.opened: dict[str, int] = {}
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

    # ── 真正的查询 ────────────────────────────────────────────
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

            return {
                "symbol": {
                    "name": re.sub(r"^.*?\b([A-Za-z_]\w*)\s*\(.*$", r"\1", item.get("name", "")) if item else None,
                    "detail": item.get("detail") if item else None,
                    "kind": item.get("kind") if item else None,
                    "raw": item.get("name") if item else None,
                },
                "definition": [self._loc(d) for d in raw_def],
                "references": [self._loc(r) for r in raw_ref],
                "incoming": [self._call(c, "from") for c in incoming],
                "outgoing": [self._call(c, "to") for c in outgoing],
            }

    def _loc(self, loc: dict) -> dict:
        uri = loc.get("uri") or (loc.get("targetUri") or "")
        rng = loc.get("range") or loc.get("targetRange") or {}
        start = rng.get("start", {})
        return {
            "path": self._rel(uri),
            "line": start.get("line", 0) + 1,
            "col": start.get("character", 0) + 1,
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


# ── 模块导航树 ────────────────────────────────────────────────
def build_tree() -> list[dict]:
    """按 src/ 下的一级模块目录聚合，附带每个文件的符号数（用轻量正则，不求精确）。"""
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
    return [
        {"module": k, "files": sorted(v, key=lambda x: x["path"])}
        for k, v in sorted(modules.items())
    ]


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
            return self._json({"path": rel, "text": text, "lines": text.count("\n") + 1})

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
