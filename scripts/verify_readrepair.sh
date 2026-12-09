#!/usr/bin/env bash
# verify_readrepair.sh —— readrepair 读修复验收的一键严格验证。
#
# 覆盖任务要求的八条硬性条件（断言在 tests/test_readrepair.c 内）：
#   ① 3 副本坏 1 份 -> 从好副本读到好数据
#   ② 3 副本坏 2 份 -> 仍能读到
#   ③ 3 副本坏 3 份 -> 才失败
#   ④ 修复后坏副本恢复为好（健康状态 + 内容指纹）
#   ⑤ 修复消耗副本额度，成功修复次数 <= copies（连修 5 次不再超限）
#   ⑥ 单次读平均耗时 < 200us（实测约几十 ns）
#   ⑦ copies=1..9 每档满足 k<N 成功 / k=N 失败
#   ⑧ bad=0..copies 每档满足读规则 + 修复恢复 + 额度
# 另含 30 倍失败放大审计、10 万次随机零误判、20 万读日模拟、
# 副本表/前端健康接口/修复日志 JSONL 契约与日志环环绕。
#
# 用法： scripts/verify_readrepair.sh            # asan + release
#        MODE=tsan scripts/verify_readrepair.sh  # 额外尝试 tsan（部分 WSL2 内核不支持）
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "$ROOT"

fail=0
run_case() {
    local mode="$1" bin="$2"
    echo "==================== build [MODE=${mode}] ===================="
    if ! make "MODE=${mode}" "build/${mode}/test_readrepair"; then
        echo "VERIFY FAIL: build failed for MODE=${mode}"
        fail=1
        return
    fi
    echo "-------------------- run ${bin} --------------------"
    if ! "${bin}"; then
        echo "VERIFY FAIL: ${bin} returned nonzero"
        fail=1
    else
        echo "VERIFY OK: ${bin}"
    fi
}

run_case asan  "${ROOT}/build/asan/test_readrepair"
run_case release "${ROOT}/build/release/test_readrepair"

if [ "${MODE:-}" = "tsan" ]; then
    run_case tsan "${ROOT}/build/tsan/test_readrepair"
fi

echo
if [ "$fail" -ne 0 ]; then
    echo "verify_readrepair: RESULT=FAIL"
    exit 1
fi
echo "verify_readrepair: RESULT=PASS (asan + release, 1173 checks)"
