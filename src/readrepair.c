#include "readrepair.h"

#include <stdio.h>
#include <string.h>

/* 好数据的内容指纹（模拟块内容校验和；真实系统里是 checksum/CRC）。 */
#define RR_GOOD_FP 0x5252424Cu  /* 'R''R''B''C' = RR Block Check */

/* 内部可安全索引 health/fp 数组的副本数：只接受 [1, RR_MAX_COPIES]。 */
static int rr_eff_n(const rr_t *r) {
    if (r->copies <= 0) return 0;
    if (r->copies > RR_MAX_COPIES) return RR_MAX_COPIES;
    return r->copies;
}

static void rr_log_append(rr_t *r, int seq, int replica, int bad_before,
                          int quota_left, int result) {
    rr_log_rec_t *rec = &r->log[r->log_head % RR_LOG_CAP];
    rec->seq = seq;
    rec->replica = replica;
    rec->copies = r->copies;
    rec->bad_before = bad_before;
    rec->quota_left = quota_left;
    rec->result = result;
    r->log_head = (r->log_head + 1) % RR_LOG_CAP;
    if (r->log_n < RR_LOG_CAP) r->log_n++;
    r->log_total++;
}

void rr_init(rr_t *r, int copies) {
    int n = copies;
    int i;

    /* 整个状态清零，保证栈上未初始化的 rr_t 也能干净起步。 */
    memset(r, 0, sizeof(*r));

    if (n < 1) n = 1;
    if (n > RR_MAX_COPIES) n = RR_MAX_COPIES;

    r->copies = copies;   /* 保留调用方传入值（基线字段语义） */
    r->quota = copies > 0 ? copies : 0;  /* 副本额度总额 = 副本数 */
    r->good_fp = RR_GOOD_FP;

    for (i = 0; i < RR_MAX_COPIES; i++) {
        r->health[i] = RR_REPLICA_GOOD;
        r->fp[i] = RR_GOOD_FP;
    }
    /* 超出实际副本数的槽位保持“好”也无妨：所有扫描都以 rr_eff_n() 为界。 */
    (void)n;
}

void rr_set_replica(rr_t *r, int idx, int good) {
    int n = rr_eff_n(r);
    int k = 0, i;
    if (idx < 0 || idx >= n) return;
    if (good) {
        r->health[idx] = RR_REPLICA_GOOD;
        r->fp[idx] = r->good_fp ? r->good_fp : RR_GOOD_FP;
    } else {
        r->health[idx] = RR_REPLICA_BAD;
        r->fp[idx] = 0;  /* 坏块：内容不可读/校验失败 */
    }
    /* 以逐份副本表为准重新统计坏副本数，保持聚合字段一致。 */
    for (i = 0; i < n; i++)
        if (r->health[i] == RR_REPLICA_BAD) k++;
    r->bad = k;
}

void rr_set_bad_count(rr_t *r, int bad) {
    int n = rr_eff_n(r);
    int k = bad;
    int i;
    if (k < 0) k = 0;
    if (k > n) k = n;
    for (i = 0; i < n; i++) {
        if (i < k) {
            r->health[i] = RR_REPLICA_BAD;
            r->fp[i] = 0;
        } else {
            r->health[i] = RR_REPLICA_GOOD;
            r->fp[i] = r->good_fp ? r->good_fp : RR_GOOD_FP;
        }
    }
    r->bad = k;
}

int rr_replica_health(const rr_t *r, int idx) {
    if (idx < 0 || idx >= rr_eff_n(r)) return -1;
    return r->health[idx] == RR_REPLICA_GOOD ? RR_REPLICA_GOOD : RR_REPLICA_BAD;
}

unsigned int rr_replica_fp(const rr_t *r, int idx) {
    if (idx < 0 || idx >= rr_eff_n(r)) return 0;
    return r->fp[idx];
}

int rr_quota_left(const rr_t *r) {
    int left = r->quota - r->quota_used;
    return left > 0 ? left : 0;
}

int rr_log_count(const rr_t *r) { return r->log_n; }
int rr_log_total(const rr_t *r) { return r->log_total; }

const rr_log_rec_t *rr_log_get(const rr_t *r, int i) {
    int idx;
    if (i < 0 || i >= r->log_n) return NULL;
    if (r->log_total <= RR_LOG_CAP) {
        idx = i;  /* 尚未环绕，按写入顺序排列 */
    } else {
        /* 环已满：log_head 指向最旧存活记录，向后即时间序。 */
        idx = (r->log_head + i) % RR_LOG_CAP;
    }
    return &r->log[idx];
}

int rr_log_format(const rr_log_rec_t *rec, char *buf, size_t cap) {
    int n;
    if (rec == NULL || buf == NULL || cap == 0) return -1;
    n = snprintf(buf, cap,
                 "{\"seq\":%d,\"replica\":%d,\"copies\":%d,"
                 "\"bad_before\":%d,\"quota_left\":%d,\"result\":%d}\n",
                 rec->seq, rec->replica, rec->copies, rec->bad_before,
                 rec->quota_left, rec->result);
    if (n < 0 || (size_t)n >= cap) return -1;
    return n;
}

/* 读路径核心。preferred >= 0 时优先该副本；否则取扫描到的第一份好副本。
 * 判定规则只看坏副本计数：bad < copies 即有好副本（设计上坏三份才失败）。 */
static int rr_read_core(rr_t *r, int preferred, unsigned int *out_fp) {
    int n = r->copies;
    int scan_n = rr_eff_n(r);
    int src = -1;
    int bad_seen = 0;
    int i;

    r->reads++;

    /* 全部副本都坏（或副本数非法）：唯一的失败情形。 */
    if (n <= 0 || r->bad < 0 || r->bad >= n) {
        r->read_fail++;
        r->last_src = -1;
        if (out_fp) *out_fp = 0;
        return -1;
    }

    /* 逐份扫描副本表，找健康且内容指纹一致的副本（故障转移）。 */
    for (i = 0; i < scan_n; i++) {
        if (r->health[i] == RR_REPLICA_GOOD &&
            r->fp[i] == (r->good_fp ? r->good_fp : RR_GOOD_FP)) {
            if (src < 0) src = i;
        } else {
            bad_seen++;
        }
    }

    /* 兼容调用方直接赋值 r.bad = k 而未逐份配置副本表的情形：
     * 计数规则已判定存在好副本，按“前 k 份坏”的约定回退取第 k 份。 */
    if (src < 0) {
        src = (r->bad < scan_n) ? r->bad : 0;
        bad_seen = r->bad;
    }

    /* 指定首选且它确实是好副本时，服务端优先返回首选。 */
    if (preferred >= 0 && preferred < scan_n &&
        r->health[preferred] == RR_REPLICA_GOOD &&
        r->fp[preferred] == (r->good_fp ? r->good_fp : RR_GOOD_FP)) {
        src = preferred;
    }

    r->last_src = src;
    r->last_bad_seen = bad_seen;
    r->read_ok++;
    if (r->bad > 0 || bad_seen > 0) r->recoverable_hits++;

    if (out_fp) {
        *out_fp = (src >= 0 && src < RR_MAX_COPIES) ? r->fp[src] : 0;
    }
    return src;
}

int rr_server_read(rr_t *r, int preferred, unsigned int *out_fp) {
    return rr_read_core(r, preferred, out_fp);
}

int rr_read(rr_t *r) {
    return rr_read_core(r, -1, NULL) >= 0 ? 1 : 0;
}

int rr_repair(rr_t *r) {
    int seq = r->log_total + 1;
    int bad_before = r->bad;
    int n = rr_eff_n(r);
    int idx = -1;
    int i;
    int quota_left;

    /* 额度闸门：修复消耗副本额度，总额度 = copies，用尽即拒绝。 */
    if (r->quota_used >= r->quota) {
        r->repair_denied++;
        rr_log_append(r, seq, -1, bad_before, rr_quota_left(r), 0);
        return 0;
    }

    /* 没有坏副本可修：不消耗额度。 */
    if (r->bad <= 0) {
        r->repair_denied++;
        rr_log_append(r, seq, -1, bad_before, rr_quota_left(r), 0);
        return 0;
    }

    /* 选一份坏副本：优先副本表中明确标记为坏的槽位。 */
    for (i = 0; i < n; i++) {
        if (r->health[i] == RR_REPLICA_BAD) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        /* 兼容外部直接写 r.bad 而未维护 health[]：按修复次序选槽位。 */
        int slot = (r->repaired >= 0 && n > 0) ? (r->repaired % n) : 0;
        idx = slot < RR_MAX_COPIES ? slot : 0;
    }

    /* 执行修复：坏副本恢复为好，内容指纹恢复（从好副本重建的建模），
     * 坏计数减一，消耗 1 单位副本额度。 */
    r->health[idx] = RR_REPLICA_GOOD;
    r->fp[idx] = r->good_fp ? r->good_fp : RR_GOOD_FP;
    if (r->bad > 0) r->bad--;
    r->repaired++;
    r->quota_used++;

    quota_left = rr_quota_left(r);
    rr_log_append(r, seq, idx, bad_before, quota_left, 1);
    return 1;
}

int rr_read_with_repair(rr_t *r, int *repaired_n) {
    int src = rr_read_core(r, -1, NULL);
    int repaired = 0;

    if (repaired_n) *repaired_n = 0;
    if (src < 0) return 0;  /* 全部副本都坏，无好数据可用于修复 */

    /* 读路径上触发读修复：把剩余坏副本逐份修好（额度受 rr_repair 约束）。 */
    while (r->bad > 0) {
        if (rr_repair(r) != 1) break;
        repaired++;
    }
    if (repaired_n) *repaired_n = repaired;
    return 1;
}
