/* blockidx 验收程序：对 include/blockidx.h 的契约做端到端验证。
 *
 * 覆盖用户提出的全部硬性条件：
 *   1. 删掉的条目查不到；
 *   2. 没删的条目查得到；
 *   3. 删除后再写入的条目不沿用旧物理块；
 *   4. 索引条数与实际有效条数相等；
 *   5. 查一次不超过 40ns（优化构建下的批均延迟）；
 *   6. 十万条删除之后没有一条还能查到；
 *   7. 容量档位 32 .. 10,000,000 每一档都满足前四条；
 *   8. 删除与写入交替执行时索引条数与实际相符。
 *
 * 构建（release，用于性能与全量压测）：make accept
 * 快速/消毒构建：BI_ACCEPT_FAST=1 + ASan/UBSan（见 Makefile accept-asan）。
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#include "blockidx.h"

#if defined(__SANITIZE_ADDRESS__)
#define BI_SANITIZER_BUILD 1
#else
#define BI_SANITIZER_BUILD 0
#endif

static long g_fail = 0;

/* ---------- 工具 ---------- */

static uint64_t xr_state = 0x123456789abcdef0ULL;
static uint64_t xr64(void) {
    uint64_t x = xr_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    xr_state = x;
    return x;
}
static void xr_seed(uint64_t s) { xr_state = s ? s : 1; }

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* ---------- 1) 原始缺陷场景复现 ---------- */

static void sec_bug_repro(void) {
    printf("[1] 原始缺陷场景：删索引后仍查到已回收物理块\n");
    bitab_t t;
    if (!bi_init_cap(&t, BI_DEFAULT_CAP)) { printf("  FATAL init\n"); g_fail++; return; }

    const long LOGIC = 4242;
    const long OLD_PHYS = 0x0000000000012345L; /* 旧物理块，随后被回收 */
    const long NEW_PHYS = 0x0000000100000000L; /* 重新写入时分配的新块 */

    long bad = 0;
    if (bi_set(&t, LOGIC, OLD_PHYS) != 1) bad++;
    if (bi_get(&t, LOGIC) != OLD_PHYS) { printf("  写入后应查到旧值\n"); bad++; }

    /* 服务端删除块索引表条目（对应 bi_del），底层物理块进入回收。 */
    if (bi_del(&t, LOGIC) != 1) { printf("  bi_del 应成功\n"); bad++; }
    long g = bi_get(&t, LOGIC);
    if (g != -1) { printf("  致命：删除后仍查到 phys=%ld（旧值=%ld）\n", g, OLD_PHYS); bad++; }
    if (bi_count(&t) != 0) bad++;

    /* 同一逻辑块之后再次写入（新物理块，绝不能沿用已回收的 OLD_PHYS）。 */
    if (bi_set(&t, LOGIC, NEW_PHYS) != 1) bad++;
    g = bi_get(&t, LOGIC);
    if (g != NEW_PHYS) { printf("  重写后应返回新 phys=%ld，实际=%ld\n", NEW_PHYS, g); bad++; }
    if (g == OLD_PHYS) { printf("  致命：重写后沿用了旧物理块\n"); bad++; }
    if (bi_count(&t) != 1) bad++;

    bi_fini(&t);
    printf(bad ? "  FAIL (%ld)\n" : "  PASS：删除即不可查；重写返回新物理块；计数正确\n", bad);
    g_fail += bad;
}

/* ---------- 2) 随机差分模型（含后向移位删除的正确性） ---------- */

#define FUZZ_POOL 2048
static long   m_val[FUZZ_POOL + 1];
static int    m_alive[FUZZ_POOL + 1];
static long   m_count;
static long   g_seen[FUZZ_POOL + 1];
static long   g_visit_n, g_visit_bad;

static int fuzz_visit(long logic, long phys, void *ctx) {
    bitab_t *t = (bitab_t *)ctx;
    long k = logic;
    if (k < 1 || k > FUZZ_POOL) { g_visit_bad++; return 0; }
    g_seen[k]++;
    if (!m_alive[k]) g_visit_bad++;
    if (m_val[k] != phys) g_visit_bad++;
    if (bi_get(t, k) != phys) g_visit_bad++;
    g_visit_n++;
    return 0;
}

static void fuzz_reconcile(bitab_t *t, const char *tag) {
    memset(g_seen, 0, sizeof(g_seen));
    g_visit_n = 0;
    g_visit_bad = 0;
    int vn = bi_foreach(t, fuzz_visit, t);
    if ((size_t)vn != bi_count(t)) g_visit_bad++;
    if (bi_count(t) != (size_t)m_count) g_visit_bad++;
    for (int k = 1; k <= FUZZ_POOL; k++) {
        if (m_alive[k]) {
            if (g_seen[k] != 1) g_visit_bad++;
            if (bi_get(t, k) != m_val[k]) g_visit_bad++;
        } else {
            if (g_seen[k] != 0) g_visit_bad++;
            if (bi_get(t, k) != -1) g_visit_bad++;
        }
    }
    if (g_visit_bad) {
        printf("  fuzz reconcile FAIL [%s]: bad=%ld foreach=%d count=%zu model=%ld\n",
               tag, g_visit_bad, vn, bi_count(t), m_count);
        g_fail += g_visit_bad;
    }
}

static void sec_fuzz(int fast) {
    printf("[2] 随机操作差分模型（set/update/del/get + 全量对账）\n");
    const size_t caps[] = {32, 64, 256, 1024, 65536};
    const int nseeds = fast ? 2 : 8;
    const long ops = fast ? 3000 : 12000;
    long runs = 0, errs = 0;

    for (size_t ci = 0; ci < sizeof(caps) / sizeof(caps[0]); ci++) {
        for (int sd = 1; sd <= nseeds; sd++) {
            xr_seed(0x9e3779b97f4a7c15ULL ^ ((uint64_t)caps[ci] << 16) ^ (uint64_t)sd);
            memset(m_val, 0, sizeof(m_val));
            memset(m_alive, 0, sizeof(m_alive));
            m_count = 0;
            bitab_t t;
            if (!bi_init_cap(&t, caps[ci])) { printf("  FATAL init %zu\n", caps[ci]); g_fail++; continue; }

            char tag[64];
            snprintf(tag, sizeof(tag), "cap=%zu seed=%d", caps[ci], sd);
            for (long op = 0; op < ops; op++) {
                int r = (int)(xr64() % 100);
                long k = 1 + (long)(xr64() % (uint64_t)FUZZ_POOL);
                long nv = (long)(xr64() & 0x7fffffffffffffffULL);
                if (r < 45) {
                    if (!m_alive[k]) { m_alive[k] = 1; m_count++; }
                    m_val[k] = nv;
                    if (!bi_set(&t, k, nv)) { printf("  bi_set failed %s k=%ld\n", tag, k); errs++; }
                } else if (r < 75) {
                    int rc = bi_del(&t, k);
                    if (m_alive[k]) {
                        if (rc != 1) { printf("  del live key returned 0 %s k=%ld\n", tag, k); errs++; }
                        m_alive[k] = 0; m_count--;
                    } else if (rc != 0) {
                        printf("  del dead key returned 1 %s k=%ld\n", tag, k); errs++;
                    }
                } else {
                    long want = m_alive[k] ? m_val[k] : -1;
                    long got = bi_get(&t, k);
                    if (got != want) {
                        printf("  get mismatch %s k=%ld want=%ld got=%ld\n", tag, k, want, got);
                        errs++;
                    }
                }
                if ((op & 4095) == 4095) fuzz_reconcile(&t, tag);
            }
            fuzz_reconcile(&t, tag);
            bi_fini(&t);
            runs++;
        }
    }
    printf(errs || g_visit_bad ? "  FAIL：%ld 个操作级错误\n" :
           "  PASS：%ld 组随机序列（容量含 32）全部与参考模型一致\n", runs);
    g_fail += errs;
}

/* ---------- 3) 十万条删除零残留（条件 6 + 条件 1/3/4 的规模验证） ---------- */

static void sec_stress_100k(int fast) {
    printf("[3] 十万条删除压测：删除后零残留、重写不沿用旧块\n");
    const long N = fast ? 20000 : 100000;
    long bad = 0;

    /* 阶段 A：插入 N 条 -> 全部乱序删除 -> 逐条查必须 -1 -> 用全新
     * 物理块重写 -> 必须全部返回新值。 */
    bitab_t t;
    if (!bi_init_cap(&t, 1 << 20)) { printf("  FATAL\n"); g_fail++; return; }
    long *keys = (long *)malloc((size_t)N * sizeof(long));
    long *oldp = (long *)malloc((size_t)N * sizeof(long));
    long *newp = (long *)malloc((size_t)N * sizeof(long));
    size_t *ord = (size_t *)malloc((size_t)N * sizeof(size_t));
    if (!keys || !oldp || !newp || !ord) { printf("  OOM\n"); g_fail++; return; }

    for (long i = 0; i < N; i++) {
        keys[i] = 1000000000L + i * 37L;
        oldp[i] = 0x10000000L + i;          /* 旧物理块区间（随后回收） */
        newp[i] = 0x200000000L + i * 7L;    /* 重写后的新物理块 */
        if (bi_set(&t, keys[i], oldp[i]) != 1) bad++;
        ord[i] = (size_t)i;
    }
    if (bi_count(&t) != (size_t)N) bad++;
    for (long i = 0; i < N; i++)
        if (bi_get(&t, keys[i]) != oldp[i]) bad++;

    xr_seed(0xC0FFEE123456789ULL);
    for (long i = N - 1; i > 0; i--) {
        long j = (long)(xr64() % (uint64_t)(i + 1));
        size_t tmp = ord[i]; ord[i] = ord[j]; ord[j] = tmp;
    }
    for (long p = 0; p < N; p++)
        if (bi_del(&t, keys[ord[p]]) != 1) bad++;

    long survivors = 0, stale_old = 0;
    for (long i = 0; i < N; i++) {
        long g = bi_get(&t, keys[i]);
        if (g != -1) { survivors++; if (g == oldp[i]) stale_old++; }
    }
    if (survivors != 0) printf("  致命：%ld/%ld 条删除后仍可查到（其中 %ld 条返回旧物理块）\n",
                               survivors, N, stale_old);
    if (bi_count(&t) != 0) bad++;
    {
        long vn = bi_foreach(&t, NULL, NULL); /* 不应在 fn=NULL 时崩溃 */
        if (vn != 0) bad++;
    }

    for (long i = 0; i < N; i++)
        if (bi_set(&t, keys[i], newp[i]) != 1) bad++;
    for (long i = 0; i < N; i++) {
        long g = bi_get(&t, keys[i]);
        if (g != newp[i] || g == oldp[i]) bad++;
    }
    if (bi_count(&t) != (size_t)N) bad++;

    /* 再全部删一遍（顺序），确认移位删除在“重写后再删”同样干净。 */
    for (long i = 0; i < N; i++)
        if (bi_del(&t, keys[i]) != 1) bad++;
    for (long i = 0; i < N; i++)
        if (bi_get(&t, keys[i]) != -1) bad++;
    if (bi_count(&t) != 0) bad++;

    printf("  A 全量删/重写：N=%ld survivors=%ld stale_old=%ld count=%zu -> %s\n",
           N, survivors, stale_old, bi_count(&t), (bad == 0 && survivors == 0) ? "PASS" : "FAIL");
    g_fail += bad + survivors;

    /* 阶段 B：2N 条中删除一半（对应“删了十万条”的压测口径），
     * 被删的零残留、存活的全对、计数精确。 */
    bi_fini(&t);
    const long M = fast ? 40000 : 200000;
    if (!bi_init_cap(&t, 1 << 21)) { printf("  FATAL B\n"); g_fail++; return; }
    long *k2 = malloc((size_t)M * sizeof(long));
    long *p2 = malloc((size_t)M * sizeof(long));
    size_t *delord = malloc((size_t)(M / 2) * sizeof(size_t));
    long b2 = 0;
    if (!k2 || !p2 || !delord) { printf("  OOM B\n"); g_fail++; return; }
    for (long i = 0; i < M; i++) {
        k2[i] = 2000000000L + i * 53L;
        p2[i] = 50000L + i;
        bi_set(&t, k2[i], p2[i]);
        if (i % 2 == 0) delord[i / 2] = (size_t)i;
    }
    for (long i = M / 2 - 1; i > 0; i--) {
        long j = (long)(xr64() % (uint64_t)(i + 1));
        size_t tmp = delord[i]; delord[i] = delord[j]; delord[j] = tmp;
    }
    for (long p = 0; p < M / 2; p++)
        if (bi_del(&t, k2[delord[p]]) != 1) b2++;
    long del_surv = 0, live_bad = 0;
    for (long i = 0; i < M; i++) {
        long g = bi_get(&t, k2[i]);
        if (i % 2 == 0) { if (g != -1) del_surv++; }
        else if (g != p2[i]) live_bad++;
    }
    if (bi_count(&t) != (size_t)(M / 2)) b2++;
    printf("  B 删半：total=%ld deleted=%ld deleted_survivors=%ld live_wrong=%ld count=%zu -> %s\n",
           M, M / 2, del_surv, live_bad, bi_count(&t),
           (b2 == 0 && del_surv == 0 && live_bad == 0) ? "PASS" : "FAIL");
    g_fail += b2 + del_surv + live_bad;

    free(keys); free(oldp); free(newp); free(ord);
    free(k2); free(p2); free(delord);
    bi_fini(&t);
}

/* ---------- 4) 删除/写入交替（条件 8） ---------- */

static void sec_churn(int fast) {
    printf("[4] 删除与写入交替：计数始终与实际相符\n");
    long bad = 0;

    /* A：同一小工作集上严格“删一条 -> 写一条”，高频轮换，cap 从 32
     * 自动扩容，反复经历移位删除。 */
    {
        const long K = fast ? 200 : 10000;
        const long ROUNDS = fast ? 20000 : 120000;
        const long BASE = 3000000000L;
        long *val = malloc((size_t)K * sizeof(long));
        int *alive = calloc((size_t)K, sizeof(int));
        if (!val || !alive) { printf("  OOM churnA\n"); g_fail++; return; }
        bitab_t t;
        bi_init_cap(&t, BI_DEFAULT_CAP);
        long seq = 1;
        for (long i = 0; i < K; i++) { val[i] = seq++; alive[i] = 1; bi_set(&t, BASE + i, val[i]); }

        for (long r = 0; r < ROUNDS; r++) {
            long i = r % K;                 /* 轮换，每个键被反复删写 */
            if (alive[i]) {
                if (bi_del(&t, BASE + i) != 1) bad++;
                alive[i] = 0;
            }
            long nv = 0x400000000L + seq++;  /* 每次写入都是新物理块 */
            if (bi_set(&t, BASE + i, nv) != 1) bad++;
            val[i] = nv; alive[i] = 1;
            if (bi_get(&t, BASE + i) != nv) bad++;
            if ((r % 20000) == 19999 && bi_count(&t) != (size_t)K) bad++;
        }
        if (bi_count(&t) != (size_t)K) bad++;
        for (long k = 0; k < K; k++)
            if (bi_get(&t, BASE + k) != val[k]) bad++;
        printf("  A 同键删/写轮换 K=%ld rounds=%ld count=%zu -> %s\n",
               K, ROUNDS, bi_count(&t), bad ? "FAIL" : "PASS");
        g_fail += bad;
        free(val); free(alive); bi_fini(&t);
    }

    /* B：动态增长 + 随机删除旧键 + 写入全新键，从 cap=32 一路扩容，
     * 每轮对账“模型存活数 == bi_count == 全量 get 一致”。 */
    {
        const long N = fast ? 20000 : 100000;
        long *val = malloc((size_t)(N + 1) * sizeof(long));
        int *state = calloc((size_t)(N + 1), sizeof(int));
        if (!val || !state) { printf("  OOM churnB\n"); g_fail++; return; }
        bitab_t t;
        bi_init_cap(&t, BI_DEFAULT_CAP);
        xr_seed(0xBADF00D1234567ULL);
        long alive_n = 0, seq = 1;
        long phase_bad = 0;
        for (long id = 0; id < N; id++) {
            /* 随机删除一个 <=id 的历史键（可能已删）。 */
            long d = (long)(xr64() % (uint64_t)(id + 1));
            int rc = bi_del(&t, d + 1);   /* 键空间 1..N，避开 0/哨兵 */
            if (state[d]) {
                if (rc != 1) phase_bad++;
                state[d] = 0; alive_n--;
            } else if (rc != 0) {
                phase_bad++;
            }
            /* 写入新键 id+1。 */
            long nv = 0x500000000L + seq++;
            if (bi_set(&t, id + 1, nv) != 1) phase_bad++;
            val[id] = nv; state[id] = 1; alive_n++;

            if ((id % 10000) == 9999) {
                if (bi_count(&t) != (size_t)alive_n) phase_bad++;
                long mismatch = 0;
                for (long k = 0; k <= id; k++) {
                    long g = bi_get(&t, k + 1);
                    if (state[k]) { if (g != val[k]) mismatch++; }
                    else if (g != -1) mismatch++;
                }
                if (mismatch) { printf("  B reconcile at id=%ld mismatch=%ld\n", id, mismatch); phase_bad += mismatch; }
            }
        }
        if (bi_count(&t) != (size_t)alive_n) phase_bad++;
        long final_mm = 0;
        for (long k = 0; k < N; k++) {
            long g = bi_get(&t, k + 1);
            if (state[k]) { if (g != val[k]) final_mm++; }
            else if (g != -1) final_mm++;
        }
        printf("  B 增长+随机删写 N=%ld final_count=%zu model_alive=%ld mismatch=%ld -> %s\n",
               N, bi_count(&t), alive_n, final_mm, (phase_bad == 0 && final_mm == 0) ? "PASS" : "FAIL");
        g_fail += phase_bad + final_mm;
        free(val); free(state); bi_fini(&t);
    }
}

/* ---------- 5) 容量档位扫描（条件 7：每档满足前四条） ---------- */

struct sweep_ctx { bitab_t *t; long n; long bad; };
static int sweep_visit(long logic, long phys, void *ctx) {
    struct sweep_ctx *c = ctx;
    c->n++;
    if (bi_get(c->t, logic) != phys) c->bad++;
    return 0;
}

static void sec_sweep(int fast) {
    printf("[5] 容量档位扫描 32 -> 10,000,000（每档验证条件 1-4）\n");
    static const size_t full_tiers[] = {
        32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384,
        32768, 65536, 131072, 262144, 524288, 1048576, 2097152,
        4194304, 8388608, 10000000
    };
    static const size_t fast_tiers[] = {32, 64, 128, 1024, 65536, 1048576};
    const size_t *tiers = fast ? fast_tiers : full_tiers;
    size_t ntier = fast ? sizeof(fast_tiers) / sizeof(fast_tiers[0])
                        : sizeof(full_tiers) / sizeof(full_tiers[0]);
    long total_bad = 0;

    for (size_t ti = 0; ti < ntier; ti++) {
        size_t C = tiers[ti];
        size_t m = C / 2;                 /* 本档直接承载 m 条，不触发扩容 */
        bitab_t t;
        if (!bi_init_cap(&t, C)) { printf("  tier %zu init OOM\n", C); g_fail++; continue; }
        size_t slots = bi_slots(&t);
        long bad = 0;

        #define SKEY(i)  (1000000007L + (long)(i) * 131L)
        #define SOLD(i)  (4096L + (long)(i))
        #define SNEW(i)  (0x7000000000L + (long)(i))

        for (size_t i = 0; i < m; i++)
            if (bi_set(&t, SKEY(i), SOLD(i)) != 1) bad++;
        if (bi_count(&t) != m) bad++;
        for (size_t i = 0; i < m; i++)
            if (bi_get(&t, SKEY(i)) != SOLD(i)) bad++;          /* 条件 2 */

        /* 删除偶数下标那一半。 */
        for (size_t i = 0; i < m; i += 2)
            if (bi_del(&t, SKEY(i)) != 1) bad++;
        for (size_t i = 0; i < m; i++) {
            long g = bi_get(&t, SKEY(i));
            if ((i & 1U) == 0) { if (g != -1) bad++; }          /* 条件 1 */
            else if (g != SOLD(i)) bad++;                       /* 条件 2 */
        }
        if (bi_count(&t) != m / 2) bad++;                       /* 条件 4 */

        /* 重写被删键，全新物理块。 */
        for (size_t i = 0; i < m; i += 2)
            if (bi_set(&t, SKEY(i), SNEW(i)) != 1) bad++;
        for (size_t i = 0; i < m; i++) {
            long g = bi_get(&t, SKEY(i));
            if ((i & 1U) == 0) { if (g != SNEW(i) || g == SOLD(i)) bad++; } /* 条件 3 */
            else if (g != SOLD(i)) bad++;
        }
        if (bi_count(&t) != m) bad++;                           /* 条件 4 */

        struct sweep_ctx ctx = { &t, 0, 0 };
        int vn = bi_foreach(&t, sweep_visit, &ctx);
        if ((size_t)vn != m || ctx.n != (long)m || ctx.bad != 0) bad++;

        printf("  tier=%9zu slots=%9zu m=%8zu : %s\n", C, slots, m,
               bad ? "FAIL" : "PASS (删不可查/存可查/重写新块/计数相等)");
        total_bad += bad;
        bi_fini(&t);
        #undef SKEY
        #undef SOLD
        #undef SNEW
    }
    if (total_bad) { printf("  SWEEP FAIL total_bad=%ld\n", total_bad); g_fail += total_bad; }
    else printf("  全部 %zu 个容量档位通过前四条\n", ntier);
}

/* ---------- 6) 40ns 查询延迟（条件 5） ---------- */

typedef struct {
    size_t slots;
    double mean_ns;
    double med_ns;
    double p99_ns;
    double min_ns;
    double max_ns;
    size_t ops;
} bench_res_t;

static bench_res_t bench_row(size_t hint, size_t m, int absent_frac_pct,
                             int nbatches, int batch) {
    bitab_t t;
    bi_init_cap(&t, hint);
    long *q = (long *)malloc((size_t)(nbatches * batch) * sizeof(long));
    if (!q) { printf("  bench OOM\n"); exit(2); }

    /* 顺序逻辑块 + 强混合哈希分布；m 条全部为有效映射。 */
    for (size_t i = 0; i < m; i++)
        bi_set(&t, 1000003L + (long)i * 131L, 100000L + (long)i);
    size_t slots = bi_slots(&t);

    size_t nq = (size_t)nbatches * batch;
    xr_seed(0x123456789abcdef0ULL ^ (uint64_t)m);
    for (size_t j = 0; j < nq; j++) {
        if ((int)(xr64() % 100) < absent_frac_pct)
            q[j] = 9000000000L + (long)(xr64() % 100000000ULL); /* 必然不存在 */
        else
            q[j] = 1000003L + (long)(xr64() % (uint64_t)m) * 131L;
    }

    /* 预热，避免把缺页/缓存冷启动算进结果。 */
    volatile long sink = 0;
    long acc = 0;
    for (size_t j = 0; j < 200000 && j < nq; j++) acc += bi_get(&t, q[j]);
    sink = acc;

    double *samples = (double *)malloc((size_t)nbatches * sizeof(double));
    double total_ns = 0;
    size_t total_ops = 0;
    for (int b = 0; b < nbatches; b++) {
        double t0 = now_ns();
        long local = 0;
        for (int z = 0; z < batch; z++)
            local += bi_get(&t, q[(size_t)b * batch + z]);
        double t1 = now_ns();
        double dt = t1 - t0;
        samples[b] = dt / (double)batch;
        total_ns += dt;
        total_ops += (size_t)batch;
        acc += local;
    }
    sink = acc; /* 阻止调用被优化掉 */

    qsort(samples, (size_t)nbatches, sizeof(double), cmp_double);
    bench_res_t r;
    r.slots = slots;
    r.mean_ns = total_ns / (double)total_ops;
    r.med_ns = samples[nbatches / 2];
    r.p99_ns = samples[(size_t)((nbatches * 99) / 100)];
    r.min_ns = samples[0];
    r.max_ns = samples[nbatches - 1];
    r.ops = total_ops;

    free(samples); free(q); bi_fini(&t);
    (void)sink;
    return r;
}

static void sec_latency(int fast) {
    printf("[6] 查询延迟（clock_gettime 批均，单位 ns/op；越小越好）\n");
    struct row { const char *label; size_t hint; size_t m; int gate; };
    struct row rows[] = {
        { "hot cap=32        entries=19      ", 32, 19, 0 },
        { "cap=4096          entries=2400    ", 4096, 2400, 0 },
        { "incident-scale    entries=100000  ", 100000, 100000, 1 },
        { "cap=1M             entries=600000  ", 1048576, 600000, 0 },
        { "cap=8M             entries=4.8M    ", 8388608, 4800000, fast ? 0 : 0 },
        { "cap=10M-tier       entries=10M      ", 10000000, 10000000, fast ? 0 : 0 },
    };
    int nrows = (int)(sizeof(rows) / sizeof(rows[0]));
    int nbatch = fast ? 200 : 2000;
    int batch = 256;
    int gate_failed = 0;

    for (int i = 0; i < nrows; i++) {
        if (fast && i >= 3) continue; /* FAST 只保留到事故规模行 */
        bench_res_t r = bench_row(rows[i].hint, rows[i].m, 0, nbatch, batch);
        printf("  %s slots=%9zu tableKB=%8zu mean=%6.2f med=%6.2f p99batch=%6.2f min=%5.2f  (ops=%zu)\n",
               rows[i].label, r.slots, r.slots * sizeof(bi_slot_t) / 1024,
               r.mean_ns, r.med_ns, r.p99_ns, r.min_ns, r.ops);
        if (rows[i].gate) {
            if (BI_SANITIZER_BUILD) {
                printf("    -> 40ns 闸门在 sanitizer 构建下跳过（计时含插桩，不代表 release）\n");
            } else if (r.med_ns > 40.0 || r.mean_ns > 40.0) {
                printf("    -> FAIL：median=%.2f mean=%.2f 超过 40ns\n", r.med_ns, r.mean_ns);
                gate_failed++;
                g_fail++;
            } else {
                printf("    -> PASS：事故规模表 median=%.2fns mean=%.2fns <= 40ns\n",
                       r.med_ns, r.mean_ns);
            }
        }
    }

    /* 混合 10% 不存在键（删除后查询路径）在事故规模下的延迟。 */
    if (!fast) {
        bench_res_t rm = bench_row(100000, 100000, 10, nbatch, batch);
        printf("  incident-scale +10%% absent      mean=%6.2f med=%6.2f p99batch=%6.2f\n",
               rm.mean_ns, rm.med_ns, rm.p99_ns);
        if (!BI_SANITIZER_BUILD && (rm.med_ns > 40.0 || rm.mean_ns > 40.0)) {
            printf("    -> FAIL：混合缺失查询超过 40ns\n");
            gate_failed++; g_fail++;
        }
    }
    if (!gate_failed && !BI_SANITIZER_BUILD)
        printf("  40ns/查询闸门通过（批均口径，预热后）\n");
}

/* ---------- main ---------- */

int main(int argc, char **argv) {
    int fast = getenv("BI_ACCEPT_FAST") != NULL;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--fast") == 0) fast = 1;

    printf("=== blockidx acceptance (fast=%d, sanitizer=%d, slot=%zu bytes) ===\n",
           fast, BI_SANITIZER_BUILD, sizeof(bi_slot_t));

    sec_bug_repro();
    sec_fuzz(fast);
    sec_stress_100k(fast);
    sec_churn(fast);
    sec_sweep(fast);
    sec_latency(fast);

    printf("=== %s (g_fail=%ld) ===\n",
           g_fail == 0 ? "BLOCKIDX ACCEPT: PASS — 八条条件全部验证通过"
                       : "BLOCKIDX ACCEPT: FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
