#!/usr/bin/env python3
"""wq_serve 的端到端验收客户端（仅用 Python 标准库，直连不走代理）。

用法：python3 -I acceptance/http_e2e.py <base_url> <db_path> <obj_root>

覆盖：健康检查、队列深度接口、前端页面、同扇区 20 次写不合并、
相邻 32 扇区链合并为 1 组（31 次合并）、SQLite 队列表对账、
对象存储对象数量与逐块负载读回。任何断言失败以非零退出。
"""
import http.client
import json
import os
import sqlite3
import struct
import sys


def main():
    base = sys.argv[1].rstrip("/")
    db_path = sys.argv[2]
    obj_root = sys.argv[3]
    host, port = base.split("//")[1].split(":")
    port = int(port)
    fails = []
    checks = 0

    def check(cond, msg):
        nonlocal checks
        checks += 1
        if not cond:
            fails.append(msg)
            print("FAIL:", msg)

    def call(method, path, body=None):
        conn = http.client.HTTPConnection(host, port, timeout=10)
        data = json.dumps(body).encode() if body is not None else None
        headers = {"Content-Type": "application/json"} if data else {}
        conn.request(method, path, body=data, headers=headers)
        resp = conn.getresponse()
        raw = resp.read()
        conn.close()
        try:
            return resp.status, json.loads(raw.decode())
        except Exception:
            return resp.status, raw.decode("utf-8", "replace")

    st, h = call("GET", "/api/health")
    check(st == 200 and h.get("ok") == 1, f"health bad: {st} {h}")

    st, q = call("GET", "/api/queues")
    check(st == 200 and isinstance(q.get("queues"), list), f"queues bad: {st} {q}")

    conn = http.client.HTTPConnection(host, port, timeout=10)
    conn.request("GET", "/")
    page = conn.getresponse().read().decode("utf-8", "replace")
    conn.close()
    check("写盘队列深度监控" in page and "/api/queues" in page, "index.html missing expected content")

    def depth_of(queues, name):
        for qq in queues.get("queues", []):
            if qq.get("name") == name:
                return qq
        return None

    # 同扇区 20 次：深度应到 20，flush 后 20 组、0 合并
    for _ in range(20):
        st, r = call("POST", "/api/write", {"queue": "qdepth", "sec": 42, "len": 1})
        check(st == 200 and r.get("ok") == 1, f"qdepth write failed: {st} {r}")
    st, q = call("GET", "/api/queues")
    d = depth_of(q, "qdepth")
    check(d is not None and d["depth"] == 20, f"qdepth depth={d and d['depth']} want 20")

    st, r = call("POST", "/api/flush", {"queue": "qdepth"})
    check(st == 200 and r.get("groups_landed") == 20 and r.get("merges") == 0,
          f"qdepth flush bad: {r}")
    st, q = call("GET", "/api/queues")
    d = depth_of(q, "qdepth")
    check(d["depth"] == 0 and d["total_landed"] == 20 and d["total_groups"] == 20
          and d["total_merges"] == 0, f"qdepth counters bad: {d}")

    # 相邻 32 链：深度 32，flush 后 1 组、31 次合并、长度总量 32
    for i in range(32):
        st, r = call("POST", "/api/write",
                     {"queue": "qchain", "sec": 1000 + i, "len": 1})
        check(st == 200 and r.get("ok") == 1, f"qchain write {i} failed: {st} {r}")
    st, q = call("GET", "/api/queues")
    d = depth_of(q, "qchain")
    check(d is not None and d["depth"] == 32, f"qchain depth={d and d['depth']} want 32")

    st, r = call("POST", "/api/flush", {"queue": "qchain"})
    check(st == 200 and r.get("groups_landed") == 1 and r.get("merges") == 31,
          f"qchain flush bad: {r}")
    st, q = call("GET", "/api/queues")
    d = depth_of(q, "qchain")
    check(d["depth"] == 0 and d["total_landed"] == 32 and d["total_groups"] == 1
          and d["total_merges"] == 31, f"qchain counters bad: {d}")

    # SQLite 队列表对账
    con = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)
    cur = con.cursor()
    rows = {r[0]: (r[1], r[2]) for r in cur.execute(
        "SELECT queue, COUNT(*), SUM(landed) FROM wq_writes GROUP BY queue").fetchall()}
    check(rows.get("qdepth") == (20, 20), f"wq_writes qdepth={rows.get('qdepth')}")
    check(rows.get("qchain") == (32, 32), f"wq_writes qchain={rows.get('qchain')}")
    landed = {r[0]: r[1:] for r in cur.execute(
        "SELECT queue, COUNT(*), SUM(writes_merged), SUM(merge_actions), SUM(len) "
        "FROM wq_landed GROUP BY queue").fetchall()}
    check(landed.get("qdepth") == (20, 20, 0, 20), f"wq_landed qdepth={landed.get('qdepth')}")
    check(landed.get("qchain") == (1, 32, 31, 32), f"wq_landed qchain={landed.get('qchain')}")
    con.close()

    # 对象存储：21 个对象；逐块校验确定性负载
    bucket = os.path.join(obj_root, "wq-landed")
    keys = []
    for root_dir, _dirs, files in os.walk(bucket):
        for f in files:
            keys.append(os.path.relpath(os.path.join(root_dir, f), bucket))
    check(len(keys) == 21, f"object count={len(keys)} want 21")

    def verify_object(key, first_seq, parts):
        data = open(os.path.join(bucket, key), "rb").read()
        if len(data) != parts * 16:
            return f"{key} len {len(data)} != {parts*16}"
        for k in range(parts):
            seq = struct.unpack_from("<Q", data, k * 16)[0]
            if seq != first_seq + k:
                return f"{key} block {k} seq {seq} != {first_seq + k}"
        return None

    err = verify_object("qchain-0.obj", 0, 32)
    check(err is None, err or "qchain object payload mismatch")
    for seq in range(20):
        err = verify_object(f"qdepth-{seq}.obj", seq, 1)
        check(err is None, err or f"qdepth object {seq} mismatch")

    result = {"http_e2e": "ok" if not fails else "fail",
              "checks": checks, "failures": fails,
              "queues_api": q.get("queues")}
    print("WQ_HTTP_E2E_RESULT " + json.dumps(result, ensure_ascii=False))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
