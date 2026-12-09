#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""dentcache 产品链路端到端验收：

真实启动 server/dentcache_server（链接修复后的 src/dentcache.c + SQLite
directory_cache 表），通过 HTTP 接口验证：
  1. 三个正好 32 字符的事故名字都能加入、按同名查到各自节点号；
  2. 64 字符名字可加可查；不同名字不串号；同名重复加入幂等；
  3. 每次 /api/lookup 使数据库里该行 hit_count 加一，/api/entries 按条返回；
  4. 前端页面与静态资源可访问，页面包含命中次数展示所需结构；
  5. 重启服务后缓存表数据与命中次数仍在（缓存表落数据库）。

仅使用 Python 标准库。退出码 0 = 全部通过。
"""
from __future__ import annotations

import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

# 本机验收全程访问 127.0.0.1；某些 shell 的 no_proxy 写成 "127.*"，
# Python urllib 不会把其中的 '*' 当通配，可能误走本机代理导致偶发超时。
# 显式禁用代理，所有请求直连测试服务器。
urllib.request.install_opener(urllib.request.build_opener(urllib.request.ProxyHandler({})))

ROOT = Path(__file__).resolve().parent.parent
SERVER_BIN = ROOT / "acceptance" / "build" / "dentcache_server"
REPORTS = ROOT / "acceptance" / "reports"

failures: list[str] = []
checks = 0


def check(cond: bool, msg: str) -> None:
    global checks
    checks += 1
    print(("  PASS " if cond else "  FAIL ") + msg)
    if not cond:
        failures.append(msg)


def free_port() -> int:
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]
    finally:
        s.close()


def http(method: str, port: int, path: str, body: bytes | None = None,
         ctype: str | None = None, timeout: float = 5.0):
    url = f"http://127.0.0.1:{port}{path}"
    headers = {"Accept": "application/json"}
    data = None
    if body is not None:
        data = body
        headers["Content-Type"] = ctype or "application/x-www-form-urlencoded"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, dict(resp.getheaders()), resp.read()
    except urllib.error.HTTPError as e:
        return e.code, dict(e.getheaders()), e.read()


def wait_health(port: int, deadline_s: float = 8.0) -> None:
    deadline = time.time() + deadline_s
    last = b""
    while time.time() < deadline:
        try:
            st, _, raw = http("GET", port, "/api/health", timeout=1.5)
            if st == 200 and json.loads(raw).get("ok"):
                return
            last = raw
        except Exception as e:  # 服务还没起来
            last = str(e).encode()
        time.sleep(0.15)
    raise RuntimeError(f"server not healthy; last={last[:300]!r}")


def start_server(port: int, db_path: Path, logf):
    env = dict(os.environ)
    env.update({
        "DNCACHE_PORT": str(port),
        "DNCACHE_DB": str(db_path),
        "DNCACHE_WEB": str(ROOT / "web"),
    })
    return subprocess.Popen(
        [str(SERVER_BIN)], cwd=str(ROOT), env=env,
        stdout=logf, stderr=subprocess.STDOUT,
        start_new_session=True,
    )


def stop_server(proc: subprocess.Popen) -> None:
    if proc.poll() is not None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        os.killpg(proc.pid, 9)
        proc.wait(timeout=5)


def main() -> int:
    if not SERVER_BIN.exists():
        print("server binary missing, running server/build.sh ...")
        r = subprocess.run(["bash", str(ROOT / "server" / "build.sh")], cwd=str(ROOT))
        if r.returncode != 0:
            print("FATAL: server build failed")
            return 2

    REPORTS.mkdir(parents=True, exist_ok=True)
    workdir = Path(tempfile.mkdtemp(prefix="dentcache-e2e-"))
    db_path = workdir / "dentcache.db"
    server_log = REPORTS / "e2e-server.log"
    logf = open(server_log, "wb")  # noqa: SIM115 - kept for process lifetime

    port = free_port()
    proc = None
    try:
        print(f"== e2e workspace: {workdir}")
        print(f"== server port: {port}")
        proc = start_server(port, db_path, logf)
        wait_health(port)
        check(True, "GET /api/health -> ok")

        # ---- 1. 三个 32 字符事故名（前 31 字节相同，末字节不同） ----
        long32 = ["a" * 31 + str(1 + k) for k in range(3)]
        inos = [101, 102, 103]
        for name, ino in zip(long32, inos):
            body = urllib.parse.urlencode({"name": name, "ino": str(ino)}).encode()
            st, _, raw = http("POST", port, "/api/entries", body)
            data = json.loads(raw)
            check(st == 200 and data.get("ok") and data.get("created") is True,
                  f"POST 32-char name {name[-1]} -> created (status={st}, {raw[:120]!r})")

        # 同名重复加入：幂等、不新建行。
        body = urllib.parse.urlencode({"name": long32[0], "ino": str(inos[0])}).encode()
        st, _, raw = http("POST", port, "/api/entries", body)
        data = json.loads(raw)
        check(st == 200 and data.get("ok") and data.get("created") is False,
              "duplicate add of same 32-char name is idempotent (created=false)")

        # ---- 2. 查询三个长名，各自回到自己的节点号；命中计数递增 ----
        for name, ino in zip(long32, inos):
            q = "/api/lookup?name=" + urllib.parse.quote(name, safe="")
            st, _, raw = http("GET", port, q)
            data = json.loads(raw)
            check(st == 200 and data.get("found") is True and data.get("ino") == ino,
                  f"lookup 32-char name ...{name[-1]} -> ino {ino} (got {data.get('ino')})")

        # 对第一个长名再查两次，使其在 trio 循环的 1 次之外再 +2。
        for _ in range(2):
            http("GET", port, "/api/lookup?name=" + urllib.parse.quote(long32[0], safe=""))

        # 不同长名不得串号：查 name0 绝不能返回 102/103（这一次也计入 hit_count）。
        st, _, raw = http("GET", port, "/api/lookup?name=" + urllib.parse.quote(long32[0], safe=""))
        check(json.loads(raw).get("ino") == 101, "long names never alias each other")

        # ---- 3. 64 字符名字 + 前缀链不串号 ----
        name64 = ("B" * 63) + "Z"
        check(len(name64) == 64, "64-char fixture length")
        body = urllib.parse.urlencode({"name": name64, "ino": "6400"}).encode()
        st, _, raw = http("POST", port, "/api/entries", body)
        check(st == 200 and json.loads(raw).get("ok"), "POST 64-char name")
        st, _, raw = http("GET", port, "/api/lookup?name=" + urllib.parse.quote(name64, safe=""))
        check(json.loads(raw).get("ino") == 6400, "lookup 64-char name -> 6400")

        prefix63 = name64[:63]  # 63 个 B
        body = urllib.parse.urlencode({"name": prefix63, "ino": "6300"}).encode()
        http("POST", port, "/api/entries", body)
        st, _, raw = http("GET", port, "/api/lookup?name=" + urllib.parse.quote(prefix63, safe=""))
        check(json.loads(raw).get("ino") == 6300, "63-char prefix distinct from 64-char name")
        st, _, raw = http("GET", port, "/api/lookup?name=" + urllib.parse.quote(name64, safe=""))
        check(json.loads(raw).get("ino") == 6400, "64-char name still -> 6400 (not prefix)")

        # 超长名字被接口拒绝（契约上限 64）。
        too_long = "c" * 65
        body = urllib.parse.urlencode({"name": too_long, "ino": "1"}).encode()
        st, _, raw = http("POST", port, "/api/entries", body)
        check(st == 400 and json.loads(raw).get("ok") is False, "65-char name rejected with 400")

        # 未命中。
        st, _, raw = http("GET", port, "/api/lookup?name=not-there-xyz")
        d = json.loads(raw)
        check(st == 200 and d.get("found") is False and d.get("ino") == -1, "missing name -> found=false, ino=-1")

        # ---- 4. /api/entries 按条返回命中次数 ----
        st, headers, raw = http("GET", port, "/api/entries")
        ctype = headers.get("Content-Type", "")
        entries = json.loads(raw)
        check(st == 200 and "application/json" in ctype, f"/api/entries JSON (ctype={ctype})")
        by_name = {e["name"]: e for e in entries["entries"]}
        check(entries["count"] == 5, f"exactly 5 rows (3 long + L64 + prefix63), count={entries['count']}")
        check(by_name[long32[0]]["ino"] == 101, "entries row long0 ino=101")
        # long0 被查 4 次：trio 循环 1 + 追加 2 + 串号复核 1。
        check(by_name[long32[0]]["hit_count"] == 4,
              f"long0 hit_count persisted/returned = 4 (got {by_name[long32[0]]['hit_count']})")
        check(by_name[long32[1]]["hit_count"] == 1, "long1 hit_count=1")
        # name64 被查 2 次：自身往返 1 + 与 63 前缀区分后复核 1。
        check(by_name[name64]["hit_count"] == 2,
              f"L64 hit_count=2 (got {by_name[name64]['hit_count']})")

        st, _, raw = http("GET", port, "/api/stats")
        stats = json.loads(raw)
        check(stats.get("ok") and stats.get("cache_entries") == 5, f"/api/stats cache_entries=5 ({stats})")
        check(stats.get("misses", 0) >= 1, "stats records at least one miss")

        # ---- 5. 前端页面与静态资源 ----
        st, headers, raw = http("GET", port, "/")
        html = raw.decode("utf-8", errors="replace")
        check(st == 200 and "text/html" in headers.get("Content-Type", "") and "目录缓存" in html,
              "GET / serves Chinese frontend index")
        check("/app.js" in html and "/styles.css" in html, "index references app.js and styles.css")
        st, _, raw = http("GET", port, "/app.js")
        check(st == 200 and b"api/entries" in raw and b"hit_count" in raw, "app.js served and talks to API")
        st, _, raw = http("GET", port, "/styles.css")
        check(st == 200 and b"len-badge" in raw, "styles.css served")

        # ---- 6. 重启：数据与命中次数从数据库恢复 ----
        stop_server(proc)
        proc = None
        logf.flush()
        proc = start_server(port, db_path, logf)
        wait_health(port)
        st, _, raw = http("GET", port, "/api/entries")
        entries2 = json.loads(raw)
        by_name2 = {e["name"]: e for e in entries2["entries"]}
        check(entries2["count"] == 5, f"after restart rows still 5 (count={entries2['count']})")
        check(by_name2[long32[0]]["hit_count"] == 4,
              f"hit_count survived restart = 4 (got {by_name2.get(long32[0], {}).get('hit_count')})")
        check(by_name2[long32[2]]["ino"] == 103, "node mapping survived restart")

        print(f"\nE2E: {checks} checks, {len(failures)} failures")
        if failures:
            print("--- server log tail ---")
            try:
                print(server_log.read_bytes()[-2000:].decode("utf-8", "replace"))
            except Exception:
                pass
            return 1
        print("E2E RESULT: PASS")
        return 0
    except Exception as e:
        print(f"E2E FATAL: {type(e).__name__}: {e}")
        try:
            print(server_log.read_bytes()[-2000:].decode("utf-8", "replace"))
        except Exception:
            pass
        return 2
    finally:
        if proc is not None:
            stop_server(proc)
        logf.close()
        shutil.rmtree(workdir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
