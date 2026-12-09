/*
 * test_readrepair.c —— 读修复验收测试
 *
 * 对应任务里的八条硬性要求：
 *   ① 副本数 3、坏 1 份：从好副本读到好数据；
 *   ② 副本数 3、坏 2 份：仍能从仅剩的好副本读到；
 *   ③ 副本数 3、坏 3 份：才允许失败；
 *   ④ 修复之后，坏的那份恢复成好的；
 *   ⑤ 修复消耗副本额度，修复次数受副本数限制（旧实现连修 5 次、repaired=5）；
 *   ⑥ 读一次不超过 200us；
 *   ⑦ 副本数从 1 到 9 每一档都满足前三条（坏 k<N 成功、k=N 失败）；
 *   ⑧ 坏块数从 0 到副本数每一档都满足前四条（含修复恢复与额度）。
 * 另含压测三十倍误报审计、十万次随机矩阵零误判、一天 20 万读口径核对，
 * 以及副本表 / 前端健康接口 / 修复日志 JSONL（对象存储）的契约演示。
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "readrepair.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, ...) do {                                                 \
    g_checks++;                                                                \
    if (!(cond)) {                                                             \
        g_failures++;                                                          \
        printf("  FAIL: ");                                                    \
        printf(__VA_ARGS__);                                                   \
        printf("\n");                                                          \
    }                                                                          \
} while (0)

static unsigned g_rng = 0x5252424Cu;
static unsigned rnd_u(void) {
    g_rng = g_rng * 1103515245u + 12345u;
    return g_rng >> 16;
}

static long long now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* ---------- ①②③ 三份副本的现场叙事：坏 1 / 坏 2 / 坏 3 ---------- */
static void test_three_replica_scenarios(void) {
    rr_t r;
    unsigned int fp = 0;
    int src;

    /* ① 坏一份：主副本 0 坏，副本 1、2 完好且数据指纹一致。 */
    rr_init(&r, 3);
    rr_set_replica(&r, 0, 0);
    CHECK(r.bad == 1, "① N=3 k=1: bad=%d want 1", r.bad);
    CHECK(rr_replica_health(&r, 0) == RR_REPLICA_BAD, "① replica0 reported bad");
    CHECK(rr_replica_health(&r, 1) == RR_REPLICA_GOOD, "① replica1 good");
    CHECK(rr_replica_health(&r, 2) == RR_REPLICA_GOOD, "① replica2 good");
    CHECK(rr_replica_fp(&r, 0) == 0, "① bad replica content fingerprint invalid");

    /* 服务端读路径首选主副本 0（坏），必须故障转移到好副本。 */
    src = rr_server_read(&r, 0, &fp);
    CHECK(src == 1, "① failover source=%d want 1", src);
    CHECK(fp == r.good_fp && fp == rr_replica_fp(&r, 1),
          "① served data fingerprint matches the good replica (fp=0x%08x)", fp);
    CHECK(rr_read(&r) == 1, "① rr_read returns success");
    CHECK(r.read_ok == 2 && r.read_fail == 0, "① stats ok=%d fail=%d", r.read_ok, r.read_fail);
    CHECK(r.recoverable_hits >= 2, "① recoverable-hit counter=%d", r.recoverable_hits);

    /* ② 坏两份：0、1 坏，只剩副本 2 是好的。 */
    rr_init(&r, 3);
    rr_set_replica(&r, 0, 0);
    rr_set_replica(&r, 1, 0);
    CHECK(r.bad == 2, "② N=3 k=2: bad=%d want 2", r.bad);
    src = rr_server_read(&r, 0, &fp);
    CHECK(src == 2, "② sole good replica source=%d want 2", src);
    CHECK(fp == r.good_fp, "② data read from the last good copy, fp=0x%08x", fp);
    CHECK(rr_read(&r) == 1, "② rr_read still succeeds with two bad copies");

    /* 首选本身是好副本时，服务端应直接用首选（不绕路）。 */
    rr_init(&r, 3);
    src = rr_server_read(&r, 2, &fp);
    CHECK(src == 2 && fp == r.good_fp, "preferred-good fast path src=%d", src);

    /* ③ 坏三份：没有任何好副本，才允许失败。 */
    rr_init(&r, 3);
    rr_set_bad_count(&r, 3);
    CHECK(r.bad == 3, "③ N=3 k=3: bad=%d want 3", r.bad);
    src = rr_server_read(&r, 0, &fp);
    CHECK(src == -1 && fp == 0, "③ all-bad server read returns -1/ fp=0");
    CHECK(rr_read(&r) == 0, "③ rr_read returns failure only when all 3 are bad");
    /* 上面 server_read 与 rr_read 各做了一次全坏读，失败计数应为 2。 */
    CHECK(r.read_fail == 2 && r.read_ok == 0 && r.last_src == -1,
          "③ failure stats ok=%d fail=%d last_src=%d", r.read_ok, r.read_fail, r.last_src);
}

/* ---------- ④⑤ 修复恢复 + 副本额度 ---------- */
static void test_repair_recovery_and_quota(void) {
    rr_t r;
    int outcomes[6];
    int i, ok_logs, deny_logs;
    char line[256];
    int n;

    /* ④ 坏的那份修复后恢复成好的，内容指纹恢复。 */
    rr_init(&r, 3);
    rr_set_replica(&r, 0, 0);
    CHECK(rr_read(&r) == 1, "④ read before repair ok via replicas");
    CHECK(rr_repair(&r) == 1, "④ rr_repair succeeds on the bad copy");
    CHECK(r.bad == 0, "④ bad count after repair=%d want 0", r.bad);
    CHECK(rr_replica_health(&r, 0) == RR_REPLICA_GOOD, "④ repaired replica health=good");
    CHECK(rr_replica_fp(&r, 0) == r.good_fp, "④ repaired replica content restored");
    CHECK(r.repaired == 1 && r.quota_used == 1 && rr_quota_left(&r) == 2,
          "④ one repair consumed one quota: repaired=%d used=%d left=%d",
          r.repaired, r.quota_used, rr_quota_left(&r));
    CHECK(rr_read(&r) == 1, "④ read after repair succeeds");
    CHECK(rr_server_read(&r, 0, NULL) == 0, "④ repaired primary serves again (src=0)");

    /* ⑤ 修复消耗副本额度：copies=2、两份都坏，连修 5 次。
     * 旧实现：5 次全部成功、repaired=5，远超副本数。 */
    rr_init(&r, 2);
    rr_set_bad_count(&r, 2);
    for (i = 0; i < 5; i++) outcomes[i] = rr_repair(&r);
    CHECK(outcomes[0] == 1 && outcomes[1] == 1, "⑤ first two repairs succeed");
    CHECK(outcomes[2] == 0 && outcomes[3] == 0 && outcomes[4] == 0,
          "⑤ repairs #3..#5 rejected once quota (=copies=2) exhausted");
    CHECK(r.repaired == 2, "⑤ repaired=%d want cap copies=2 (bug was 5)", r.repaired);
    CHECK(r.quota_used == 2 && rr_quota_left(&r) == 0, "⑤ quota fully consumed");
    CHECK(r.repair_denied == 3, "⑤ denied calls=%d want 3", r.repair_denied);
    CHECK(r.bad == 0, "⑤ both bad copies recovered");
    CHECK(rr_read(&r) == 1, "⑤ read succeeds after quota-bounded repair");

    /* 每条调用都有日志；成功/拒绝分类与时间序正确。 */
    CHECK(rr_log_count(&r) == 5 && rr_log_total(&r) == 5,
          "⑤ log ring holds %d / total %d", rr_log_count(&r), rr_log_total(&r));
    ok_logs = deny_logs = 0;
    for (i = 0; i < rr_log_count(&r); i++) {
        const rr_log_rec_t *L = rr_log_get(&r, i);
        CHECK(L != NULL, "⑤ log[%d] readable", i);
        if (L->result == 1) ok_logs++; else deny_logs++;
    }
    CHECK(ok_logs == 2 && deny_logs == 3, "⑤ log results ok=%d deny=%d", ok_logs, deny_logs);
    {
        const rr_log_rec_t *l0 = rr_log_get(&r, 0);
        const rr_log_rec_t *l1 = rr_log_get(&r, 1);
        CHECK(l0->seq == 1 && l0->replica == 0 && l0->quota_left == 1 && l0->bad_before == 2,
              "⑤ log#1 seq=%d rep=%d left=%d bad_before=%d", l0->seq, l0->replica,
              l0->quota_left, l0->bad_before);
        CHECK(l1->seq == 2 && l1->replica == 1 && l1->quota_left == 0,
              "⑤ log#2 seq=%d rep=%d left=%d", l1->seq, l1->replica, l1->quota_left);
        n = rr_log_format(l0, line, sizeof(line));
        CHECK(n > 0 && strstr(line, "\"result\":1") != NULL &&
              strstr(line, "\"replica\":0") != NULL, "⑤ JSONL log record formatted");
        printf("  object-storage JSONL: %s", line);
    }

    /* 基线自带冒烟形态：rr_init(&r,2); r.bad=1; 连修 5 次。
     * 只有 1 份坏副本，所以实际修复 1 次；repaired 任何时候都不得超过 copies。 */
    rr_init(&r, 2);
    r.bad = 1;  /* 直接写聚合字段（基线测试的用法），实现必须兼容 */
    printf("readrepair: read=%d (expect 1 after repair)\n", rr_read(&r));
    for (i = 0; i < 5; i++) rr_repair(&r);
    printf("readrepair: repaired=%d copies=%d (copies only 2)\n", r.repaired, r.copies);
    CHECK(r.repaired >= 1 && r.repaired <= r.copies,
          "⑤ smoke shape repaired=%d within [1,copies=%d]", r.repaired, r.copies);
    CHECK(r.bad == 0, "⑤ smoke shape bad cleared, bad=%d", r.bad);
    CHECK(rr_read(&r) == 1, "⑤ smoke shape read ok after repair");

    /* N=3 k=3：三次修复恰好耗尽额度并全部恢复，第四次被拒。 */
    rr_init(&r, 3);
    rr_set_bad_count(&r, 3);
    CHECK(rr_repair(&r) == 1 && rr_repair(&r) == 1 && rr_repair(&r) == 1,
          "④/⑤ N=3 k=3: three repairs succeed");
    CHECK(rr_repair(&r) == 0, "⑤ fourth repair denied at quota 3");
    CHECK(r.bad == 0 && r.repaired == 3 && rr_quota_left(&r) == 0,
          "N=3 k=3 fully recovered with quota exactly used");
    CHECK(rr_read(&r) == 1, "N=3 k=3 recovered block readable");
}

/* ---------- 服务端读路径接线：读 + 读修复一体化 ---------- */
static void test_server_read_path_wiring(void) {
    rr_t r;
    int nrep = -1;
    int ok;

    /* 主副本 0 与副本 2 坏，只剩副本 1 好：一体化入口读成功并修好两份坏副本。 */
    rr_init(&r, 3);
    rr_set_replica(&r, 0, 0);
    rr_set_replica(&r, 2, 0);
    ok = rr_read_with_repair(&r, &nrep);
    CHECK(ok == 1, "server path: read succeeds via the sole good replica");
    CHECK(nrep == 2, "server path: read-repair fixed %d bad copies want 2", nrep);
    CHECK(r.bad == 0, "server path: all replicas healthy after read repair");
    CHECK(rr_replica_health(&r, 0) == RR_REPLICA_GOOD &&
          rr_replica_health(&r, 2) == RR_REPLICA_GOOD,
          "server path: both repaired replicas report good");
    CHECK(rr_quota_left(&r) == 1, "server path: quota left=%d want 1", rr_quota_left(&r));

    /* 三份全坏：无好数据可读，读失败且不凭空修复。 */
    rr_init(&r, 3);
    rr_set_bad_count(&r, 3);
    nrep = 99;
    ok = rr_read_with_repair(&r, &nrep);
    CHECK(ok == 0 && nrep == 0, "server path: all-bad fails and triggers no repair");
}

/* ---------- ⑥ 单次读延迟 <= 200us ---------- */
static void test_latency(void) {
    rr_t r;
    enum { ITERS = 200000 };
    long long t0, t1, avg_ns;
    int i;

    /* 最坏扫描形态：N=9、前 8 份坏、最后 1 份好，每次读扫满 9 个槽位。 */
    rr_init(&r, 9);
    rr_set_bad_count(&r, 8);
    for (i = 0; i < 2000; i++) rr_read(&r);  /* 预热 */

    t0 = now_ns();
    for (i = 0; i < ITERS; i++) rr_read(&r);
    t1 = now_ns();
    avg_ns = (t1 - t0) / ITERS;
    printf("⑥ latency: avg rr_read = %lld ns/读 (limit 200000 ns = 200us), N=9 k=8\n", avg_ns);
    CHECK(avg_ns < 200000, "⑥ average read cost %lld ns exceeds 200us", avg_ns);
}

/* ---------- ⑦⑧ 矩阵：copies 1..9 × bad 0..copies ---------- */
static void test_full_matrix(void) {
    int N, k, tiers = 0;
    int matrix_fail = 0;

    for (N = 1; N <= 9; N++) {
        for (k = 0; k <= N; k++) {
            rr_t r;
            int want_read = (k < N) ? 1 : 0;
            int got;
            int repaired = 0;
            int i;

            rr_init(&r, N);
            rr_set_bad_count(&r, k);
            tiers++;

            got = rr_read(&r);
            if (got != want_read) {
                matrix_fail++;
                printf("  FAIL: matrix N=%d k=%d read=%d want %d\n", N, k, got, want_read);
                g_failures++;
            }
            g_checks++;

            if (want_read) {
                /* 前 k 份被配成坏，第一份好副本下标应为 k。 */
                CHECK(r.last_src == k, "matrix N=%d k=%d source=%d want %d", N, k, r.last_src, k);
                CHECK(rr_replica_fp(&r, r.last_src) == r.good_fp,
                      "matrix N=%d k=%d served fp intact", N, k);
                CHECK(r.read_ok == 1 && r.read_fail == 0,
                      "matrix N=%d k=%d stats ok", N, k);
            } else {
                CHECK(r.last_src == -1 && r.read_fail == 1,
                      "matrix N=%d k=%d all-bad -> fail", N, k);
            }

            /* ⑧ 每一档都要能修复恢复：修 k 份坏副本，每份消耗额度。 */
            while (r.bad > 0) {
                int rc = rr_repair(&r);
                if (rc != 1) {
                    printf("  FAIL: matrix N=%d k=%d repair #%d rejected\n", N, k, repaired + 1);
                    g_failures++;
                    break;
                }
                repaired++;
                if (repaired > N) break;
            }
            CHECK(repaired == k, "matrix N=%d k=%d repaired=%d want %d", N, k, repaired, k);
            CHECK(r.bad == 0, "matrix N=%d k=%d bad=%d after repair", N, k, r.bad);
            CHECK(r.repaired <= r.copies, "matrix N=%d k=%d repaired=%d <= copies",
                  N, k, r.repaired);
            CHECK(rr_quota_left(&r) == N - k,
                  "matrix N=%d k=%d quota left=%d want %d", N, k, rr_quota_left(&r), N - k);
            for (i = 0; i < N; i++) {
                if (rr_replica_health(&r, i) != RR_REPLICA_GOOD ||
                    rr_replica_fp(&r, i) != r.good_fp) {
                    printf("  FAIL: matrix N=%d k=%d replica %d not restored\n", N, k, i);
                    g_failures++;
                }
                g_checks++;
            }
            CHECK(rr_read(&r) == 1 && r.last_src == 0,
                  "matrix N=%d k=%d readable after repair (src=0)", N, k);
        }
    }
    printf("matrix: copies 1..9 x bad 0..copies = %d tiers, matrix_fail=%d\n", tiers, matrix_fail);
    CHECK(tiers == 54 && matrix_fail == 0, "full matrix completed with zero read-rule failures");
}

/* ---------- 压测审计：旧规则失败数是实际的 30 倍 ---------- */
static void test_stress_inflation_audit(void) {
    enum { ALL_BAD_EVENTS = 10, RECOVERABLE_EVENTS = 290 };
    int incident = ALL_BAD_EVENTS + RECOVERABLE_EVENTS;
    int old_style_fail = 0, true_fail = 0, corrected_ok = 0;
    int ev;

    for (ev = 0; ev < incident; ev++) {
        rr_t r;
        rr_init(&r, 3);
        if (ev < ALL_BAD_EVENTS) {
            rr_set_bad_count(&r, 3);   /* 仅这 10 起是三份全坏（真实失败） */
        } else {
            int k = (ev & 1) ? 1 : 2;  /* 其余 290 起坏 1~2 份，总有好副本 */
            int j;
            for (j = 0; j < k; j++)
                rr_set_replica(&r, (ev + j) % 3, 0);  /* 坏副本位置轮换 */
        }

        /* 旧实现的判定：只要聚合 bad 非零就直接返回失败（seeded bug 原样）。 */
        if (r.bad != 0) old_style_fail++;

        if (rr_read(&r) == 0) {
            true_fail++;
            CHECK(r.bad == 3, "audit event %d: real failure only at 3/3 bad (k=%d)", ev, r.bad);
        } else {
            corrected_ok++;
            CHECK(rr_replica_fp(&r, r.last_src) == r.good_fp,
                  "audit event %d: every recovered read has intact data", ev);
        }
    }

    CHECK(old_style_fail == incident, "old path flags %d incidents, got %d",
          incident, old_style_fail);
    CHECK(true_fail == ALL_BAD_EVENTS, "actual failures=%d want %d", true_fail, ALL_BAD_EVENTS);
    CHECK(corrected_ok == RECOVERABLE_EVENTS, "corrected recoveries=%d want %d",
          corrected_ok, RECOVERABLE_EVENTS);
    CHECK(old_style_fail == 30 * true_fail, "inflation ratio %dx (want exactly 30x)",
          true_fail ? old_style_fail / true_fail : -1);
    printf("stress audit: old-path failures=%d, actual all-bad=%d, ratio=%dx; "
           "corrected false-failures=0\n", old_style_fail, true_fail,
           old_style_fail / true_fail);
}

/* ---------- 十万次随机 (N,k) 混合：判定与预言机零偏差 ---------- */
static void test_monte_carlo(void) {
    enum { READS = 100000 };
    int misjudged = 0;
    int i;
    for (i = 0; i < READS; i++) {
        int N = 1 + (int)(rnd_u() % 9);   /* 1..9 */
        int k = (int)(rnd_u() % (unsigned)(N + 1)); /* 0..N */
        rr_t r;
        int got, want;
        rr_init(&r, N);
        rr_set_bad_count(&r, k);
        got = rr_read(&r);
        want = (k < N) ? 1 : 0;
        if (got != want) {
            misjudged++;
            printf("  FAIL: monte carlo N=%d k=%d got=%d want=%d\n", N, k, got, want);
        }
    }
    CHECK(misjudged == 0, "monte carlo %d random reads: %d misjudged", READS, misjudged);
    printf("monte carlo: %d random (copies,bad) reads, misjudged=%d\n", READS, misjudged);
}

/* ---------- 一天 20 万读：失败口径必须等于全坏事件数 ---------- */
static void test_one_day_simulation(void) {
    enum { DAY_READS = 200000 };
    long long ok_n = 0, fail_n = 0, old_flagged = 0;
    int i;
    for (i = 0; i < DAY_READS; i++) {
        int roll = (int)(rnd_u() % 1000);
        int k;
        rr_t r;
        if (roll < 985) k = 0;        /* 98.5% 全好 */
        else if (roll < 997) k = 1;   /* 1.2% 坏一份 */
        else if (roll < 999) k = 2;   /* 0.2% 坏两份 */
        else k = 3;                   /* 0.1% 三份全坏 */
        rr_init(&r, 3);
        rr_set_bad_count(&r, k);
        if (k > 0) old_flagged++;     /* 旧路径规则：bad 非零即记失败 */
        if (rr_read(&r) == 0) {
            fail_n++;
            if (k != 3) {
                printf("  FAIL: day sim false failure at k=%d\n", k);
                g_failures++;
            }
        } else {
            ok_n++;
            if (rr_replica_fp(&r, r.last_src) != r.good_fp) {
                printf("  FAIL: day sim served corrupt data at k=%d\n", k);
                g_failures++;
            }
        }
    }
    printf("one-day sim: %d reads -> corrected ok=%lld fail=%lld "
           "(every fail was 3/3 bad); old path would have flagged %lld\n",
           DAY_READS, ok_n, fail_n, old_flagged);
    CHECK(ok_n + fail_n == DAY_READS, "day sim read count conserved");
    CHECK(fail_n > 0, "day sim exercised all-bad failures (%lld)", fail_n);
    CHECK(old_flagged > fail_n * 5, "day sim shows the inflation: old=%lld real=%lld",
          old_flagged, fail_n);
}

/* ---------- 副本表 / 前端接口 / 日志环环绕与对象存储格式 ---------- */
static void test_interface_and_log_ring(void) {
    rr_t r;
    char api[640];
    int pos, i;

    /* 接口数据：一份坏副本被读路径发现并修复，前端逐份显示健康状态。 */
    rr_init(&r, 3);
    rr_set_replica(&r, 0, 0);
    rr_server_read(&r, 0, NULL);
    rr_repair(&r);

    pos = snprintf(api, sizeof(api),
                   "{\"block\":\"blk-0042\",\"copies\":%d,\"replicas\":[", r.copies);
    for (i = 0; i < r.copies; i++) {
        int h = rr_replica_health(&r, i);
        pos += snprintf(api + pos, sizeof(api) - (size_t)pos,
                        "%s{\"id\":%d,\"health\":\"%s\",\"fp\":\"0x%08x\"}",
                        i ? "," : "", i,
                        h == RR_REPLICA_GOOD ? "good" : "bad",
                        rr_replica_fp(&r, i));
    }
    snprintf(api + pos, sizeof(api) - (size_t)pos, "]}");
    printf("frontend health API: %s\n", api);
    CHECK(strstr(api, "\"id\":0,\"health\":\"good\"") != NULL,
          "frontend API shows repaired replica 0 good");
    CHECK(strstr(api, "\"id\":1,\"health\":\"good\"") != NULL &&
          strstr(api, "\"id\":2,\"health\":\"good\"") != NULL,
          "frontend API shows replicas 1,2 good");

    printf("database replica table (rows):\n");
    for (i = 0; i < r.copies; i++)
        printf("  block=blk-0042 replica_id=%d health=%s fp=%08x\n", i,
               rr_replica_health(&r, i) == RR_REPLICA_GOOD ? "GOOD" : "BAD",
               rr_replica_fp(&r, i));

    printf("repair log JSONL -> object storage:\n");
    for (i = 0; i < rr_log_count(&r); i++) {
        char line[256];
        const rr_log_rec_t *L = rr_log_get(&r, i);
        int n = rr_log_format(L, line, sizeof(line));
        CHECK(n > 0, "log record %d formatted", i);
        printf("  %s", line);
    }

    /* 日志环环绕：对 copies=1 且无坏块的实例连调 100 次 repair（全部拒绝，
     * 但每次都记日志），环只保留最近 RR_LOG_CAP 条，累计总数=100。 */
    rr_init(&r, 1);
    for (i = 0; i < 100; i++) rr_repair(&r);
    CHECK(rr_log_total(&r) == 100, "ring total logs=%d want 100", rr_log_total(&r));
    CHECK(rr_log_count(&r) == RR_LOG_CAP, "ring retained=%d want %d",
          rr_log_count(&r), RR_LOG_CAP);
    {
        const rr_log_rec_t *oldest = rr_log_get(&r, 0);
        const rr_log_rec_t *newest = rr_log_get(&r, RR_LOG_CAP - 1);
        CHECK(oldest != NULL && oldest->seq == 37,
              "ring oldest surviving seq=%d want 37", oldest ? oldest->seq : -1);
        CHECK(newest != NULL && newest->seq == 100,
              "ring newest seq=%d want 100", newest ? newest->seq : -1);
        CHECK(rr_log_get(&r, RR_LOG_CAP) == NULL, "log index out of range returns NULL");
    }
}

int main(void) {
    printf("== readrepair acceptance tests ==\n");
    test_three_replica_scenarios();
    test_repair_recovery_and_quota();
    test_server_read_path_wiring();
    test_latency();
    test_full_matrix();
    test_stress_inflation_audit();
    test_monte_carlo();
    test_one_day_simulation();
    test_interface_and_log_ring();

    printf("\nreadrepair: %d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures != 0) {
        printf("readrepair: FAILED\n");
        return 1;
    }
    printf("readrepair: all acceptance checks passed\n");
    return 0;
}
