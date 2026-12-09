#!/usr/bin/env bash
# segmerge 八条验收的一键验证。
# 用法：bash scripts/verify_segmerge.sh [--keep-going]
#   默认任一阶段失败即退出非零；--keep-going 跑完全部阶段再汇总。
# 证据日志写到 artifacts/evidence/（该目录会被评测副本读取）。
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

EVID="artifacts/evidence"
BUILD="build/segverify"
BASELINE_SHA="ab442aca9fc954fda9153f5f8623f4c79a2ef833"
# 先清掉 Makefile 的 build/（含 asan 对象）；本脚本自己的 O2/O0/san
# 二进制放在 build/segverify/，clean 之后再建目录，且后续不再 make clean。
make clean >/dev/null 2>&1 || true
mkdir -p "$EVID" "$BUILD" "$EVID/before"

CC="${CC:-gcc}"
STD="-std=c11 -D_POSIX_C_SOURCE=200809L"
KEEP_GOING=0
[ "${1:-}" = "--keep-going" ] && KEEP_GOING=1

FAIL=0
ok()   { printf '  [PASS] %s\n' "$1"; }
bad()  { printf '  [FAIL] %s\n' "$1"; FAIL=1; }

run_stage() {
    local name="$1"; shift
    local log="$EVID/${name}.log"
    printf '\n=== stage: %s ===\n' "$name"
    "$@" >"$log" 2>&1
    local code=$?
    tail -n 25 "$log"
    if [ "$code" -eq 0 ]; then ok "$name (exit 0, log $log)";
    else bad "$name (exit $code, see $log)";
        [ "$KEEP_GOING" -eq 1 ] || exit 1;
    fi
}

echo "segmerge verification @ $(date -Is)  host=$(uname -a)"
"$CC" --version | head -1
nproc

# ---------- 0. 基线负对照：原始缺陷代码在同一复用上 merged=0 ----------
printf '\n=== stage: baseline negative control (git %s) ===\n' "$BASELINE_SHA"
git show "$BASELINE_SHA:include/segmerge.h" > "$EVID/before/segmerge.h"
git show "$BASELINE_SHA:src/segmerge.c"   > "$EVID/before/segmerge.c"
git show "$BASELINE_SHA:tests/test_segmerge.c" > "$EVID/before/test_segmerge.c"
( cd "$EVID/before" && "$CC" $STD -Wall -Wextra -I. \
    test_segmerge.c segmerge.c -o baseline_repro 2>build_baseline.warn \
    && ./baseline_repro ) | tee "$EVID/before/repro.log"
if grep -q "merged=0" "$EVID/before/repro.log"; then
    ok "baseline reproduces the bug: adjacent pair merged=0"
else
    bad "baseline control did not show merged=0 (unexpected baseline?)"
fi

# ---------- 1. -O2：完整八条正确性 + 30ns 严格时间闸门 ----------
"$CC" $STD -Wall -Wextra -O2 -Iinclude \
    tests/test_segmerge.c src/segmerge.c -o "$BUILD/accept_o2"
run_stage "accept-o2" "$BUILD/accept_o2"

"$CC" $STD -Wall -Wextra -O2 -Iinclude \
    tests/test_segmerge_bench.c src/segmerge.c -o "$BUILD/bench_o2"
run_stage "bench-o2-strict-30ns" "$BUILD/bench_o2"

# ---------- 2. -O0：调试构建下正确性同样必须全过（时间闸门按设计跳过） ----------
"$CC" $STD -Wall -Wextra -O0 -g -Iinclude \
    tests/test_segmerge.c src/segmerge.c -o "$BUILD/accept_o0"
run_stage "accept-o0" "$BUILD/accept_o0"

"$CC" $STD -Wall -Wextra -O0 -g -Iinclude \
    tests/test_segmerge_bench.c src/segmerge.c -o "$BUILD/bench_o0"
run_stage "bench-o0-informational" "$BUILD/bench_o0"

# ---------- 3. ASan + UBSan：内存/未定义行为干净 ----------
SAN="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"
"$CC" $STD -Wall -Wextra $SAN -Iinclude \
    tests/test_segmerge.c src/segmerge.c -o "$BUILD/accept_asan"
ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=0" \
    UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
    run_stage "accept-asan-ubsan" "$BUILD/accept_asan"

"$CC" $STD -Wall -Wextra $SAN -Iinclude \
    tests/test_segmerge_bench.c src/segmerge.c -o "$BUILD/bench_asan"
ASAN_OPTIONS="detect_leaks=1:halt_on_error=1" \
    run_stage "bench-asan-informational" "$BUILD/bench_asan"

# ---------- 4. 仓库 Makefile 全量回归（20 个组件的 test_* 都要 exit=0） ----------
printf '\n=== stage: make run (all 20 component tests, default asan mode) ===\n'
if make run > "$EVID/make-run.log" 2>&1; then
    if grep -E "^exit=[^0]" "$EVID/make-run.log" | grep -v "exit=0" >/dev/null; then
        bad "make run has failing test binary:"
        grep -E "^== |^exit=" "$EVID/make-run.log" | grep -B1 "exit=[^0]" || true
        [ "$KEEP_GOING" -eq 1 ] || exit 1
    else
        ok "make run: all test binaries exit=0"
    fi
else
    bad "make run itself failed (see $EVID/make-run.log)"
    tail -n 40 "$EVID/make-run.log"
    [ "$KEEP_GOING" -eq 1 ] || exit 1
fi
grep -E "^== |segmerge:|RESULT:|GATE 5|median|gate [0-9]|passed|checked" \
    "$EVID/make-run.log" | grep -iE "segmerge|RESULT|GATE|median|gate|passed|checked|==" \
    | tail -n 60 || true

# ---------- 汇总 ----------
{
    echo "segmerge verification summary @ $(date -Is)"
    echo "host: $(uname -srm) gcc: $("$CC" --version | head -1)"
    echo
    echo "--- bench-o2 key metrics ---"
    grep -E "pair inline|sg_merge two-seg|init\+2add|GATE 5|scale" "$EVID/bench-o2-strict-30ns.log" || true
    echo
    echo "--- accept-o2 tail ---"
    tail -n 8 "$EVID/accept-o2.log" || true
    echo
    echo "--- stage exit markers ---"
    for f in accept-o2 bench-o2-strict-30ns accept-o0 bench-o0-informational \
             accept-asan-ubsan bench-asan-informational make-run; do
        printf '%-28s ' "$f"
        if [ "$f" = "make-run" ]; then
            if grep -qE "^exit=[1-9]" "$EVID/$f.log"; then
                echo "HAS NON-ZERO TEST EXIT"
            else
                echo "all 21 test binaries exit=0"
            fi
        elif grep -q "FAIL\|ERROR\|runtime error" "$EVID/$f.log"; then
            echo "see log for details"
        else
            echo "clean"
        fi
    done
} | tee "$EVID/summary.txt"

if [ "$FAIL" -ne 0 ]; then
    echo "\nVERIFY RESULT: FAIL"
    exit 1
fi
echo "\nVERIFY RESULT: ALL STAGES PASSED (gate 5 strict at -O2 <= 30ns)"
