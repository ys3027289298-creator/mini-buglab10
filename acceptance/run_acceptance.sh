#!/usr/bin/env bash
# =====================================================================
# dentcache（目录缓存）总验收 —— 逐条对应任务报告中的硬性条款。
#
#   步骤 1 contract-asan : 仓库 Makefile 的 ASan+UBSan 构建并运行
#                          tests/test_dentcache.c（10744 项断言，覆盖
#                          长度 1..64、32 字符事故、一万随机名、幂等、
#                          命中计数、空指针）。
#   步骤 2 contract-o2    : 同一契约测试以 -O2 无消毒器构建运行。
#   步骤 3 perf            : acceptance/dentcache_bench.c -O2，
#                          断言 加 <= 40ns、查 <= 35ns（实测约 20~24ns）。
#   步骤 4 product-e2e   : 构建 C+SQLite 服务端，Python 标准库端到端
#                          验证 HTTP 接口 / 数据库表 / 前端 / 重启持久化。
#
# 用法：
#   ./acceptance/run_acceptance.sh            全量
#   FAST=1 ./acceptance/run_acceptance.sh     跳过 ASan 步骤
#   SKIP_E2E=1 ...                            跳过产品链路 e2e
#
# 退出码：全部步骤通过为 0，否则为 1。日志在 acceptance/reports/。
# =====================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

CC="${CC:-gcc}"
BUILD="$ROOT/acceptance/build"
REPORTS="$ROOT/acceptance/reports"
mkdir -p "$BUILD" "$REPORTS"

STAMP="$(date +%Y%m%d-%H%M%S)"
MASTER="$REPORTS/run-$STAMP.log"
LATEST="$REPORTS/latest.log"
VERDICT="$REPORTS/verdict.txt"
: > "$MASTER"
: > "$VERDICT"

FAST="${FAST:-0}"
SKIP_ASAN="${SKIP_ASAN:-0}"
SKIP_PERF="${SKIP_PERF:-0}"
SKIP_E2E="${SKIP_E2E:-0}"
if [ "$FAST" = "1" ]; then SKIP_ASAN=1; fi

# 本机回环验收不走代理（部分环境 no_proxy 的 "127.*" 不被 Python 当通配）。
export NO_PROXY="*" no_proxy="*"

FAIL_STEPS=0
STEP_NO=0

log() { echo "$@" | tee -a "$MASTER"; }

run_step() {
    local name="$1"; shift
    STEP_NO=$((STEP_NO + 1))
    local logf="$REPORTS/${STEP_NO}-${name}.log"
    log ""
    log "===== [$STEP_NO] $name ====="
    log "CMD: $*"
    "$@" >"$logf" 2>&1
    local rc=$?
    cat "$logf" >> "$MASTER"
    if [ "$rc" -eq 0 ]; then
        log "RESULT PASS  $name (log: $logf)"
    else
        log "RESULT FAIL  $name (rc=$rc, log: $logf)"
        FAIL_STEPS=$((FAIL_STEPS + 1))
    fi
    return $rc
}

log "dentcache acceptance @ $STAMP"
log "root=$ROOT cc=$CC"
"$CC" --version | head -1 | tee -a "$MASTER"
uname -a | tee -a "$MASTER"

# ---- 步骤 1：ASan + UBSan 契约（仓库标准构建） ----
if [ "$SKIP_ASAN" != "1" ]; then
    run_step contract-asan make build/asan/test_dentcache || true
    run_step contract-asan-run "$ROOT/build/asan/test_dentcache" || true
else
    log ""; log "===== [skip] contract-asan (FAST/SKIP_ASAN) ====="
fi

# ---- 步骤 2：-O2 契约 ----
run_step contract-o2-build "$CC" -std=c11 -O2 -Wall -Wextra \
    -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" \
    "$ROOT/tests/test_dentcache.c" "$ROOT/src/dentcache.c" \
    -o "$BUILD/test_dentcache_o2" || true
run_step contract-o2-run "$BUILD/test_dentcache_o2" || true

# ---- 步骤 3：性能基准（硬性 ns 预算） ----
if [ "$SKIP_PERF" != "1" ]; then
    run_step perf-build "$CC" -std=c11 -O2 -Wall -Wextra \
        -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" \
        "$ROOT/acceptance/dentcache_bench.c" "$ROOT/src/dentcache.c" \
        -o "$BUILD/dn_bench_o2" || true
    run_step perf-run "$BUILD/dn_bench_o2" || true
else
    log ""; log "===== [skip] perf ====="
fi

# ---- 步骤 4：服务端 + 数据库 + 前端 端到端 ----
if [ "$SKIP_E2E" != "1" ]; then
    run_step server-build bash "$ROOT/server/build.sh" || true
    run_step product-e2e python3 -I "$ROOT/acceptance/dentcache_e2e.py" || true
else
    log ""; log "===== [skip] product-e2e ====="
fi

# ---- 汇总 ----
log ""
log "=================================================="
if [ "$FAIL_STEPS" -eq 0 ]; then
    log "ACCEPTANCE VERDICT: PASS (all steps green)"
    echo "PASS $STAMP" > "$VERDICT"
    cp "$MASTER" "$LATEST"
    exit 0
else
    log "ACCEPTANCE VERDICT: FAIL ($FAIL_STEPS step(s) failed)"
    echo "FAIL $STAMP failures=$FAIL_STEPS" > "$VERDICT"
    cp "$MASTER" "$LATEST"
    exit 1
fi
