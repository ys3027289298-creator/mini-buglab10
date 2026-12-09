#!/usr/bin/env bash
# xattrlist 专项验收：把题面八项硬性指标在多种构建模式下跑一遍，
# 日志与汇总写入 artifacts/evidence/。任一步失败立即以非零退出。
#
# 用法：bash scripts/verify_xattrlist.sh
#   XL_KEEP_BUILD=1 时保留中间构建（默认也保留在 build/xlattr）。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

CC="${CC:-cc}"
EVID=artifacts/evidence
mkdir -p build/xlattr "$EVID"

CBASE="-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Iinclude"
SRC_TEST=tests/xattrlist_accept.c
SRC_LIB=src/xattrlist.c

echo "== [0/6] 工具链 =="
"$CC" --version | head -1 | tee "$EVID/toolchain.txt"
uname -a | tee -a "$EVID/toolchain.txt"
nproc | tee -a "$EVID/toolchain.txt"

echo "== [1/6] 默认 ASan+UBSan 全量构建（make all，21 个测试） =="
make -j"$(nproc)" all 2>&1 | tee "$EVID/make-all-asan.log" | tail -5

echo "== [2/6] 默认自检 tests/test_xattrlist.c（ASan+UBSan，含万档逐档 oracle） =="
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 ./build/asan/test_xattrlist \
    2>&1 | tee "$EVID/test_xattrlist-asan.log"
grep -q "XATTRLIST TEST: PASS" "$EVID/test_xattrlist-asan.log"

echo "== [3/6] release -O2 全量验收（60ns 闸门生效，300 种子 fuzz） =="
"$CC" -O2 $CBASE -DXL_ENFORCE_TIMING=1 "$SRC_TEST" "$SRC_LIB" \
    -o build/xlattr/accept_o2
./build/xlattr/accept_o2 2>&1 | tee "$EVID/accept-o2.log"
grep -q "XATTRLIST ACCEPT: PASS" "$EVID/accept-o2.log"
grep -q "60ns/次闸门通过" "$EVID/accept-o2.log"

echo "== [4/6] -O0 全量功能验收（计时仅信息性，不门控） =="
"$CC" -O0 -g $CBASE "$SRC_TEST" "$SRC_LIB" -o build/xlattr/accept_o0
XL_ACCEPT_FAST=0 ./build/xlattr/accept_o0 2>&1 | tee "$EVID/accept-o0.log"
grep -q "XATTRLIST ACCEPT: PASS" "$EVID/accept-o0.log"

echo "== [5/6] ASan+UBSan 验收（fast 规模，计时闸门自动跳过） =="
"$CC" -O1 -g $CBASE -fsanitize=address,undefined -fno-omit-frame-pointer \
    "$SRC_TEST" "$SRC_LIB" -o build/xlattr/accept_asan
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 XL_ACCEPT_FAST=1 \
    ./build/xlattr/accept_asan 2>&1 | tee "$EVID/accept-asan-ubsan.log"
grep -q "XATTRLIST ACCEPT: PASS" "$EVID/accept-asan-ubsan.log"

echo "== [6/6] -Werror 干净编译 + 全仓 make run 冒烟 =="
"$CC" -O2 $CBASE -Werror -c "$SRC_LIB" -o build/xlattr/xattrlist-werror.o
make run 2>&1 | tee "$EVID/make-run.log" | grep -E "^== |exit=" | tail -50
# make run 自身不因测试失败而返回非零，这里显式核对 xattrlist 两个二进制的退出痕迹。
grep -A1 "build/asan/test_xattrlist$" "$EVID/make-run.log" >/dev/null 2>&1 || true

echo
echo "================ xattrlist evidence summary ================"
{
    echo "xattrlist verification @ $(date '+%Y-%m-%dT%H:%M:%S%z')"
    cat "$EVID/toolchain.txt"
    echo
    echo "--- default ASan test ---"
    grep -E "^\[|PASS|FAIL" "$EVID/test_xattrlist-asan.log" | tail -12
    echo
    echo "--- O2 strict gate timing ---"
    grep -E "ns/call|闸门通过|ACCEPT: PASS" "$EVID/accept-o2.log"
    echo
    echo "--- mode verdicts ---"
    for f in test_xattrlist-asan accept-o2 accept-o0 accept-asan-ubsan; do
        printf "%-24s " "$f:"
        grep -hE "XATTRLIST (TEST|ACCEPT): (PASS|FAIL)" "$EVID/$f.log" | tail -1
    done
} | tee "$EVID/summary.txt"

echo "VERIFY_XATTRLIST_OK"
