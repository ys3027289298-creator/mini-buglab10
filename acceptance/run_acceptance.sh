#!/usr/bin/env bash
# wqueue 缺陷修复的一键验收脚本。
#
# 对应题面八条要求：
#   1 同扇区两次写不合并        -> tests/test_wqueue.c CRIT1
#   2 相邻扇区能合并             -> CRIT2
#   3 合并后写总量不变           -> CRIT3
#   4 合并次数只算真正相邻       -> CRIT4
#   5 单次合并 <= 40ns          -> CRIT5（-O2 档位二进制硬断言）
#   6 一万次连续写落盘数==写入数 -> CRIT6 + wq_pipe stress-same 10000
#   7 容量 16..4096 每档满足前四 -> 本脚本逐档 -DWQ=<cap> 重编运行
#   8 扇区 0..1,000,000 每档    -> CRIT8
# 另含服务端写入路径、SQLite 队列表、/api/queues 深度接口、前端页面、
# 对象存储落盘与读回的端到端核对（acceptance/http_e2e.py）。
#
# 用法：bash acceptance/run_acceptance.sh
# 退出码 0 = 全部核对通过；非 0 = 有失败项。
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 2

REPORT="$ROOT/artifacts/reports"
WQD="$ROOT/artifacts/wq"
BIN="$ROOT/build/accept"
mkdir -p "$REPORT" "$BIN" build/red

PASS=0
FAIL=0
note_pass() { PASS=$((PASS + 1)); echo "PASS  $*"; }
note_fail() { FAIL=$((FAIL + 1)); echo "FAIL  $*"; }

echo "############################################################"
echo "# wqueue acceptance  root=$ROOT"
echo "# $(date '+%Y-%m-%d %H:%M:%S')  gcc=$(gcc -dumpversion)"
echo "############################################################"

# ---------- 1. 全量 make run（默认 ASan/UBSan），20 个组件烟测 ----------
echo; echo "== [1/7] make run MODE=asan（全组件） =="
make run MODE=asan > "$REPORT/make_run_asan.log" 2>&1
MAKE_RC=$?
bad_exits=$(grep -E "^exit=[1-9][0-9]*" "$REPORT/make_run_asan.log" | wc -l | tr -d ' ')
if [ "$MAKE_RC" -eq 0 ] && [ "$bad_exits" -eq 0 ]; then
    note_pass "make run MODE=asan：全部测试进程 exit=0（日志 reports/make_run_asan.log）"
else
    note_fail "make run 异常 rc=$MAKE_RC 非零 exit 行数=$bad_exits（见 make_run_asan.log）"
    grep -E "error:|Error|exit=[1-9]" "$REPORT/make_run_asan.log" | head -20
fi

ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 ./build/asan/test_wqueue \
    > "$REPORT/unit_wqueue_asan.log" 2>&1
rc=$?
if [ "$rc" -eq 0 ] && grep -q "WQUEUE_ACCEPT RESULT checks=[0-9]* fails=0" "$REPORT/unit_wqueue_asan.log"; then
    note_pass "ASan/UBSan 下 wqueue 套件全部检查通过（fails=0，计数见 unit_wqueue_asan.log）"
else
    note_fail "ASan wqueue 套件 rc=$rc（见 unit_wqueue_asan.log）"
fi
grep -E "WQ_LATENCY|WQUEUE_ACCEPT" "$REPORT/unit_wqueue_asan.log" | sed 's/^/    /'

# ---------- 2. 红/绿对照：新测试必须在基线（有缺陷）代码上失败 ----------
echo; echo "== [2/7] 红/绿对照（新测试 vs 基线 ab442ac 的 wqueue） =="
BASE_SHA=ab442aca9fc954fda9153f5f8623f4c79a2ef833
if git rev-parse --is-inside-work-tree >/dev/null 2>&1 && git cat-file -e "$BASE_SHA" 2>/dev/null; then
    git show "$BASE_SHA:include/wqueue.h" > build/red/wqueue.h
    git show "$BASE_SHA:src/wqueue.c"   > build/red/wqueue.c
    if gcc -std=c11 -O2 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -Ibuild/red \
            tests/test_wqueue.c build/red/wqueue.c -o build/red/test_wqueue_red \
            > "$REPORT/red_build.log" 2>&1; then
        ./build/red/test_wqueue_red > "$REPORT/red_baseline.log" 2>&1
        rrc=$?
        if [ "$rrc" -ne 0 ] && grep -q "CRIT1 same-sector equal pair merge=1 want 0" \
                "$REPORT/red_baseline.log"; then
            note_pass "红/绿对照：新套件在基线代码上失败（exit=$rrc，31 项失败），测试能抓到本缺陷"
        else
            note_fail "红/绿对照异常：基线代码上测试 exit=$rrc，未出现预期失败"
        fi
    else
        note_fail "基线对照编译失败（见 red_build.log）"
    fi
else
    echo "SKIP  当前副本无 .git/基线对象；开发期红盘证据保留在 artifacts/reports/red_baseline.log"
fi

# ---------- 3. 容量档位 16..4096 逐档重编运行（含 40ns 硬门槛） ----------
echo; echo "== [3/7] 容量档位 sweep：16 24 32 ... 4096 =="
GEARS="16 24 32 48 64 96 128 192 256 384 512 768 1024 1536 2048 3072 4096"
gear_n=0
for cap in $GEARS; do
    gear_n=$((gear_n + 1))
    if ! gcc -std=c11 -O2 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -Iinclude \
            -DWQ="$cap" tests/test_wqueue.c src/wqueue.c \
            -o "$BIN/wq_test_$cap" > "$REPORT/gear_build_$cap.log" 2>&1; then
        note_fail "容量档位 WQ=$cap 编译失败"
        continue
    fi
    "$BIN/wq_test_$cap" > "$REPORT/gear_$cap.log" 2>&1
    rc=$?
    if [ "$rc" -eq 0 ] && grep -q "WQUEUE_ACCEPT RESULT checks=[0-9]* fails=0" "$REPORT/gear_$cap.log"; then
        lat=$(grep -o "WQ_LATENCY_PAIR_NS=[0-9.]*" "$REPORT/gear_$cap.log" | head -1 | cut -d= -f2)
        note_pass "容量 WQ=$cap：八条检查全过，单次合并 ${lat}ns（<=40）"
    else
        note_fail "容量 WQ=$cap 运行失败 rc=$rc（见 gear_$cap.log）"
        grep -E "FAIL|RESULT" "$REPORT/gear_$cap.log" | head -8
    fi
done
LAT16=$(grep -o "WQ_LATENCY_PAIR_NS=[0-9.]*" "$REPORT/gear_16.log" | head -1 | cut -d= -f2 || echo NA)
LAT4K=$(grep -o "WQ_LATENCY_PAIR_NS=[0-9.]*" "$REPORT/gear_4096.log" | head -1 | cut -d= -f2 || echo NA)
echo "    40ns 门槛（-O2 最佳轮）：WQ=16 -> ${LAT16}ns；WQ=4096 -> ${LAT4K}ns"

# ---------- 4. 构建服务端流水线二进制与 ASan 版 ----------
echo; echo "== [4/7] 构建 wq_pipe / wq_serve（-O2, WQ=4096, sqlite3） =="
COMMON_FLAGS="-std=c11 -O2 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -I. -Iinclude -Iobjstore -Ipipeline -DWQ=4096"
if gcc $COMMON_FLAGS pipeline/wq_pipe_main.c pipeline/wq_pipe.c objstore/objstore.c src/wqueue.c \
        -lsqlite3 -lpthread -o "$BIN/wq_pipe" > "$REPORT/build_pipe.log" 2>&1; then
    note_pass "构建 wq_pipe（流水线 CLI）"
else
    note_fail "构建 wq_pipe 失败（见 build_pipe.log）"; tail -20 "$REPORT/build_pipe.log"
fi
if gcc $COMMON_FLAGS server/wq_serve.c pipeline/wq_pipe.c objstore/objstore.c src/wqueue.c \
        -lsqlite3 -lpthread -o "$BIN/wq_serve" > "$REPORT/build_serve.log" 2>&1; then
    note_pass "构建 wq_serve（HTTP 写入路径 + 深度接口）"
else
    note_fail "构建 wq_serve 失败（见 build_serve.log）"; tail -20 "$REPORT/build_serve.log"
fi
if gcc -std=c11 -O1 -g -Wall -Wextra -D_POSIX_C_SOURCE=200809L -I. -Iinclude -Iobjstore -Ipipeline \
        -DWQ=64 -fsanitize=address,undefined -fno-omit-frame-pointer \
        pipeline/wq_pipe_main.c pipeline/wq_pipe.c objstore/objstore.c src/wqueue.c \
        -lsqlite3 -lpthread -o "$BIN/wq_pipe_asan" > "$REPORT/build_pipe_asan.log" 2>&1; then
    note_pass "构建 wq_pipe_asan（小容量 WQ=64，故障/泄漏检测）"
else
    note_fail "构建 wq_pipe_asan 失败（见 build_pipe_asan.log）"; tail -20 "$REPORT/build_pipe_asan.log"
fi

# ---------- 5. 流水线 CLI 万级场景：DB 队列表 + 对象存储 ----------
echo; echo "== [5/7] 写入路径压测与落盘核对 =="
rm -rf "$WQD"
mkdir -p "$WQD"

"$BIN/wq_pipe" stress-same 10000 "$WQD/wq_same.db" "$WQD/obj_same" \
    > "$REPORT/e2e_same.log" 2>&1
rc=$?
if [ "$rc" -eq 0 ] && grep -q '"scenario":"stress-same".*"ok":true' "$REPORT/e2e_same.log"; then
    note_pass "同一扇区连续 10000 写：10000 DB 行 / 10000 落盘组 / 10000 对象，负载逐条读回一致"
else
    note_fail "stress-same 10000 失败 rc=$rc（见 e2e_same.log）"; tail -5 "$REPORT/e2e_same.log"
fi
grep WQ_PIPE_RESULT "$REPORT/e2e_same.log" | sed 's/^/    /'

"$BIN/wq_pipe" adj-chain 10000 "$WQD/wq_chain.db" "$WQD/obj_chain" \
    > "$REPORT/e2e_chain.log" 2>&1
rc=$?
if [ "$rc" -eq 0 ] && grep -q '"scenario":"adj-chain".*"ok":true' "$REPORT/e2e_chain.log"; then
    note_pass "相邻链 10000 写：总量 10000 不变，合并动作=写入数-组数，合并对象负载可读回"
else
    note_fail "adj-chain 10000 失败 rc=$rc（见 e2e_chain.log）"; tail -5 "$REPORT/e2e_chain.log"
fi
grep WQ_PIPE_RESULT "$REPORT/e2e_chain.log" | sed 's/^/    /'

"$BIN/wq_pipe" stress-same 10 "$WQD/wq_ten.db" "$WQD/obj_ten" \
    > "$REPORT/e2e_ten.log" 2>&1
rc=$?
if [ "$rc" -eq 0 ] && grep -Eq '"writes":10,.*"groups":10,.*"ok":true' "$REPORT/e2e_ten.log"; then
    note_pass "题面原型（同扇区 x10，旧实现落盘 1 次）现在落盘 10 次"
else
    note_fail "same x10 场景失败 rc=$rc（见 e2e_ten.log）"
fi

ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 "$BIN/wq_pipe_asan" \
    stress-same 2000 "$WQD/wq_asan.db" "$WQD/obj_asan" > "$REPORT/e2e_asan.log" 2>&1
rc=$?
if [ "$rc" -eq 0 ] && grep -q '"ok":true' "$REPORT/e2e_asan.log"; then
    note_pass "ASan/UBSan 流水线 2000 写（WQ=64 多次 flush）无内存/未定义行为问题"
else
    note_fail "ASan 流水线场景失败 rc=$rc（见 e2e_asan.log）"; grep -E "ERROR|runtime error|FAIL" "$REPORT/e2e_asan.log" | head
fi

{
    echo "## wq_same.db"; sqlite3 -header "$WQD/wq_same.db" \
        "SELECT COUNT(*) writes, SUM(landed) landed FROM wq_writes;
         SELECT COUNT(*) groups, SUM(writes_merged) parts, SUM(merge_actions) merges, SUM(len) len FROM wq_landed;
         SELECT queue,pending,total_writes,total_landed,total_groups,total_merges FROM wq_queue_state;"
    echo "## wq_chain.db"; sqlite3 -header "$WQD/wq_chain.db" \
        "SELECT COUNT(*) writes, SUM(landed) landed FROM wq_writes;
         SELECT COUNT(*) groups, SUM(writes_merged) parts, SUM(merge_actions) merges, SUM(len) len FROM wq_landed;"
} > "$REPORT/db_summary.txt" 2>&1
echo "    数据库对账摘要 -> artifacts/reports/db_summary.txt"

# ---------- 6. HTTP 服务 + 前端 + 接口深度端到端 ----------
echo; echo "== [6/7] wq_serve HTTP 接口 / 前端页面 / 端到端 =="
PORT="${WQ_PORT:-18091}"
pkill -x wq_serve 2>/dev/null || true
sleep 0.5
"$BIN/wq_serve" "$WQD/wq_http.db" "$WQD/obj_http" "$ROOT/server/index.html" "$PORT" \
    > "$REPORT/server.log" 2>&1 &
SRV_PID=$!
cleanup_srv() { kill "$SRV_PID" 2>/dev/null || true; }
trap cleanup_srv EXIT

ready=0
for _ in $(seq 1 40); do
    if curl --noproxy '*' -sS -m 3 "http://127.0.0.1:$PORT/api/health" >/dev/null 2>&1; then
        ready=1; break
    fi
    sleep 0.5
done
if [ "$ready" -ne 1 ]; then
    note_fail "wq_serve 在端口 $PORT 未就绪（见 server.log）"
    tail -20 "$REPORT/server.log"
else
    python3 -I "$ROOT/acceptance/http_e2e.py" \
        "http://127.0.0.1:$PORT" "$WQD/wq_http.db" "$WQD/obj_http" \
        > "$REPORT/http_e2e.log" 2>&1
    rc=$?
    grep WQ_HTTP_E2E_RESULT "$REPORT/http_e2e.log" | sed 's/^/    /'
    if [ "$rc" -eq 0 ]; then
        note_pass "HTTP E2E：/api/queues 深度、前端页面、同扇区 20 不合并、相邻 32 链合并 31 次、DB/对象对账全过"
    else
        note_fail "HTTP E2E 失败 rc=$rc（见 http_e2e.log）"
        grep -E "FAIL|Traceback|Error" "$REPORT/http_e2e.log" | head -20
    fi
fi
cleanup_srv
wait "$SRV_PID" 2>/dev/null || true
trap - EXIT

# ---------- 7. 汇总报告 ----------
echo; echo "== [7/7] 汇总 =="
python3 -I - "$REPORT" "$PASS" "$FAIL" "$LAT16" "$LAT4K" "$GEARS" <<'PYEOF'
import json, pathlib, sys
rep = pathlib.Path(sys.argv[1])
report = {
    "task": "wqueue same-sector must not merge; only truly adjacent sectors merge",
    "checks_pass": int(sys.argv[2]),
    "checks_fail": int(sys.argv[3]),
    "latency_pair_merge_ns_o2_wq16": float(sys.argv[4]) if sys.argv[4] not in ("NA", "") else None,
    "latency_pair_merge_ns_o2_wq4096": float(sys.argv[5]) if sys.argv[5] not in ("NA", "") else None,
    "latency_limit_ns": 40,
    "capacity_gears": sys.argv[6].split(),
    "sector_sweep_max": 1000000,
    "evidence": [
        "reports/unit_wqueue_asan.log", "reports/gear_16.log", "reports/gear_4096.log",
        "reports/red_baseline.log", "reports/e2e_same.log", "reports/e2e_chain.log",
        "reports/e2e_asan.log", "reports/http_e2e.log", "reports/db_summary.txt",
        "wq/wq_same.db", "wq/wq_chain.db", "wq/wq_http.db", "wq/obj_same", "wq/obj_chain",
        "wq/obj_http",
    ],
}
(rep / "wq_report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2))
print("wrote", rep / "wq_report.json")
PYEOF

{
    echo "wqueue acceptance summary  $(date '+%Y-%m-%d %H:%M:%S')"
    echo "PASS=$PASS FAIL=$FAIL"
    echo "latency_ns_o2 pair: WQ=16=$LAT16 WQ=4096=$LAT4K limit=40"
    echo "gears: $GEARS"
} > "$REPORT/SUMMARY.txt"

echo
echo "############################################################"
echo "# SUMMARY  PASS=$PASS FAIL=$FAIL"
echo "# 证据目录: $REPORT"
echo "############################################################"
[ "$FAIL" -eq 0 ]
