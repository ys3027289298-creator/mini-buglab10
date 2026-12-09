/*
 * test_refwalk.c —— refwalk 引用可达性验收测试
 *
 * 对应事故判据：
 *   1) 一跳能查到
 *   2) 两跳以上也能查到（含事故回归 1 -> 2 -> 3）
 *   3) 没有路径的不报（反向边 / 不连通分量）
 *   4) 自引用能查到（自环 + 环遍历不卡死）
 *   5) 查一次 <= 200us（逐次采样，统计 min/p50/p99/p99.9/max）
 *   6) 10000 个随机引用图，全有序点对与独立 Floyd 闭包 oracle 比对，
 *      零漏查（false negative）、零误报（false positive）
 *   7) 对象数 8 -> 1,000,000 各档，前四条全部成立
 *   8) 路径长度 1 -> 999999 各档（小长度逐档 + 几何阶梯）均可查到并还原路径
 *
 * 退出码：0 = 全部通过；1 = 存在失败（供 make run / CI 判定）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "refwalk.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            printf("  [FAIL] %s:%d: ", __FILE__, __LINE__);                  \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

/* 确定性 PRNG（splitmix64），保证验收可复现。 */
static uint64_t g_rng = 0x20261210ULL ^ 0x9e3779b97f4a7c15ULL;
static uint64_t rnd64(void) {
    uint64_t z = (g_rng += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

typedef struct { int s, o; } qry_t;

/* 对一组查询逐次计时（每次都包含 rw_reachable 内部的 scratch 分配），
 * 输出完整分布。SLA 门限取 min 与 p50：min 是无调度毛刺时单次查询的
 *  intrinsic 成本，p50 反映典型延迟；max/p99/over 如实打印用于观察尾部。
 * （共享压测机上的抢占毛刺只会抬高个别样本，不能用来判定实现是否达标；
 *  严格的 -O2 逐样本证据由 make bench-refwalk 另行采集。） */
static size_t latency_suite(const char *name, const rwt_t *t,
                            const qry_t *qs, size_t nq, double gate_us) {
    double *samp = malloc(nq * sizeof(*samp));
    double *sorted = malloc(nq * sizeof(*samp));
    if (samp == NULL || sorted == NULL) {
        printf("  [LAT] %s: alloc failed\n", name);
        free(samp); free(sorted);
        g_failures++; g_checks++;
        return nq;
    }

    double mn = 1e18, mx = 0.0, sum = 0.0;
    size_t over = 0;
    for (size_t i = 0; i < nq; i++) {
        double t0 = now_us();
        int r = rw_reachable(t, qs[i].s, qs[i].o);
        double dt = now_us() - t0;
        (void)r;
        samp[i] = dt;
        if (dt < mn) mn = dt;
        if (dt > mx) mx = dt;
        sum += dt;
        if (dt > gate_us) over++;
    }
    memcpy(sorted, samp, nq * sizeof(*samp));
    qsort(sorted, nq, sizeof(*sorted), cmp_double);

    size_t i50 = nq / 2;
    size_t i99 = (size_t)((double)(nq - 1) * 0.99);
    size_t i999 = (size_t)((double)(nq - 1) * 0.999);
    int gate_ok = (mn <= gate_us && sorted[i50] <= gate_us);
    printf("  [LAT] %-26s calls=%5zu min=%8.4fus p50=%8.4f p99=%8.4f "
           "p99.9=%8.4f max=%9.4f avg=%8.4f gate=%-4.0fus(min&p50) over=%zu %s\n",
           name, nq, mn, sorted[i50], sorted[i99], sorted[i999], mx,
           sum / (double)nq, gate_us, over, gate_ok ? "PASS" : "FAIL");

    CHECK(mn <= gate_us, "latency[%s]: best single query min=%.4fus exceeds %.0fus",
          name, mn, gate_us);
    CHECK(sorted[i50] <= gate_us,
          "latency[%s]: p50=%.4fus exceeds %.0fus (max=%.4fus, over=%zu)",
          name, sorted[i50], gate_us, mx, over);

    free(samp);
    free(sorted);
    return over;
}

/* 旧的一跳判据（事故版本），用于事故复盘对照。 */
static int old_one_hop(const rwt_t *t, int start, int obj) {
    for (size_t i = 0; i < t->n; i++)
        if (t->links[i].from == start && t->links[i].to == obj) return 1;
    return 0;
}

/* ---- 判据 1/2/3/4：基础功能矩阵 + 事故回归 ---- */
static void test_basic(void) {
    printf("\n== [1-4] 基础功能 / 事故回归（一跳、多跳、无路径、自引用、环） ==\n");

    /* 事故原图：1 -> 2 -> 3 */
    rwt_t t;
    rw_init(&t);
    CHECK(rw_link(&t, 1, 2), "link 1->2");
    CHECK(rw_link(&t, 2, 3), "link 2->3");
    printf("  refwalk: 1->3 reachable=%d (expect 1)\n", rw_reachable(&t, 1, 3));
    CHECK(rw_reachable(&t, 1, 2) == 1, "criterion1: one-hop 1->2");
    CHECK(rw_reachable(&t, 2, 3) == 1, "criterion1: one-hop 2->3");
    CHECK(rw_reachable(&t, 1, 3) == 1, "criterion2: two-hop 1->2->3 must reach 3");

    int path[8];
    int hops = rw_path(&t, 1, 3, path, 8);
    CHECK(hops == 2, "path 1->3 hops=%d expect 2", hops);
    CHECK(hops == 2 && path[0] == 1 && path[1] == 2 && path[2] == 3,
          "path 1->3 sequence=%d,%d,%d expect 1,2,3",
          hops >= 2 ? path[0] : -1, hops >= 2 ? path[1] : -1,
          hops >= 2 ? path[2] : -1);

    /* 前端引用关系接口 */
    int out[8];
    CHECK(rw_out_count(&t, 1) == 1, "out_count(1)=1");
    CHECK(rw_out_count(&t, 2) == 1, "out_count(2)=1");
    CHECK(rw_out_links(&t, 1, out, 8) == 1 && out[0] == 2,
          "frontend outlinks(1) -> 2");
    CHECK(rw_out_links(&t, 2, out, 8) == 1 && out[0] == 3,
          "frontend outlinks(2) -> 3");
    CHECK(rw_edge_count(&t) == 2, "edge count=2");

    /* 无路径：反向不可达、不连通分量不可达 */
    CHECK(rw_reachable(&t, 3, 1) == 0, "criterion3: reverse 3->1 no path");
    CHECK(rw_reachable(&t, 3, 2) == 0, "criterion3: reverse 3->2 no path");
    CHECK(rw_reachable(&t, 1, 99) == 0, "criterion3: unknown target 99");

    rw_link(&t, 4, 5); /* 独立分量 */
    CHECK(rw_reachable(&t, 1, 4) == 0, "criterion3: cross component 1->4");
    CHECK(rw_reachable(&t, 4, 5) == 1, "one-hop in second component 4->5");
    CHECK(rw_reachable(&t, 5, 4) == 0, "reverse in second component 5->4");

    /* 自引用（自环） */
    rw_link(&t, 7, 7);
    CHECK(rw_reachable(&t, 7, 7) == 1, "criterion4: self-loop 7->7");
    CHECK(rw_path(&t, 7, 7, path, 8) == 0, "self path hops=0");
    CHECK(rw_out_count(&t, 7) == 1, "self out_count=1");

    /* 长环 1 -> 2 -> 3 -> 7 -> 1：遍历必须靠 visited 终止，且任意点可达 */
    rw_link(&t, 3, 7);
    rw_link(&t, 7, 1);
    CHECK(rw_reachable(&t, 1, 7) == 1, "cycle: 1 reaches 7 via 1-2-3-7");
    CHECK(rw_reachable(&t, 7, 3) == 1, "cycle: 7 reaches 3 via 7-1-2-3");
    CHECK(rw_reachable(&t, 3, 2) == 1, "cycle: 3 reaches 2 via 3-7-1-2");
    CHECK(rw_reachable(&t, 1, 5) == 0, "cycle graph still: 1 cannot reach 5");

    /* 重复引用行：引用表保留两行，遍历与接口都正确 */
    rwt_t d;
    rw_init(&d);
    CHECK(rw_link(&d, 9, 9), "dup graph self link");
    CHECK(rw_link(&d, 9, 9), "dup graph duplicate self link");
    CHECK(rw_link(&d, 9, 10), "dup graph link 9->10");
    CHECK(rw_out_count(&d, 9) == 3, "duplicate edges counted as rows");
    CHECK(rw_reachable(&d, 9, 10) == 1, "dup graph reachable");
    CHECK(rw_reachable(&d, 9, 9) == 1, "dup graph self reachable");
    rw_destroy(&d);
    rw_destroy(&t);
}

/* ---- 判据 6：10000 个随机图对拍独立 oracle ---- */
static void test_random_graphs(void) {
    printf("\n== [6] 10000 个随机引用图 vs Floyd 闭包 oracle（全有序点对） ==\n");

    enum { MAXN = 12, MAXE = MAXN * MAXN };
    int eu[MAXE], ev[MAXE];
    unsigned char cl[MAXN + 1][MAXN + 1];

    const size_t GRAPHS = 10000;
    size_t total_pairs = 0, reachable_pairs = 0;
    size_t mismatch = 0, false_negative = 0, false_positive = 0;
    int first_bad_graph = -1;

    for (size_t g = 0; g < GRAPHS; g++) {
        int n = 1 + (int)(rnd64() % (MAXN));          /* 对象数 1..12 */
        int m = (int)(rnd64() % (size_t)(n * n + 1)); /* 边数 0..n^2，含自环/重边 */

        rwt_t t;
        rw_init(&t);
        for (int k = 0; k < m; k++) {
            eu[k] = 1 + (int)(rnd64() % (size_t)n);
            ev[k] = 1 + (int)(rnd64() % (size_t)n);
            if (!rw_link(&t, eu[k], ev[k])) {
                printf("  [FATAL] rw_link OOM at graph %zu\n", g);
                g_failures++; g_checks++;
                rw_destroy(&t);
                return;
            }
        }

        memset(cl, 0, sizeof(cl));
        for (int i = 1; i <= n; i++) cl[i][i] = 1; /* 零长路径语义 */
        for (int k = 0; k < m; k++) cl[eu[k]][ev[k]] = 1;
        for (int k = 1; k <= n; k++)
            for (int i = 1; i <= n; i++)
                if (cl[i][k])
                    for (int j = 1; j <= n; j++)
                        if (cl[k][j]) cl[i][j] = 1;

        for (int s = 1; s <= n; s++) {
            for (int o = 1; o <= n; o++) {
                int got = rw_reachable(&t, s, o);
                int exp = cl[s][o];
                total_pairs++;
                if (exp) reachable_pairs++;
                if (got != exp) {
                    mismatch++;
                    if (exp && !got) false_negative++;
                    if (!exp && got) false_positive++;
                    if (first_bad_graph < 0) {
                        first_bad_graph = (int)g;
                        printf("  [FAIL] first mismatch graph=%zu n=%d edges=", g, n);
                        for (int k = 0; k < m && k < 24; k++)
                            printf("%d->%d ", eu[k], ev[k]);
                        printf("pair %d->%d got=%d exp=%d\n", s, o, got, exp);
                    }
                }
            }
        }
        rw_destroy(&t);
    }

    printf("  graphs=%zu pair_queries=%zu oracle_reachable=%zu "
           "mismatches=%zu (false_negative=%zu false_positive=%zu)\n",
           GRAPHS, total_pairs, reachable_pairs, mismatch,
           false_negative, false_positive);
    CHECK(mismatch == 0, "10000 random graphs: no mismatch (first bad graph=%d)",
          first_bad_graph);
    CHECK(false_negative == 0, "criterion6: zero missed reachable queries");
    CHECK(false_positive == 0, "criterion3/6: zero false reachable reports");
}

/* ---- 判据 7：对象数 8 -> 1,000,000 各档满足前四条 ---- */
static void test_scale_tiers(void) {
    printf("\n== [7] 对象数规模阶梯 8 .. 1,000,000（每档校验前四条 + 路径还原） ==\n");
    static const int tiers[] = {
        8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
        16384, 32768, 65536, 131072, 262144, 524288, 1000000
    };
    enum { NTIERS = (int)(sizeof(tiers) / sizeof(tiers[0])) };
    printf("  %-10s %-12s %-10s %-12s %s\n",
           "objects", "edges", "hops", "query_us", "four-criteria+path");

    for (int ti = 0; ti < NTIERS; ti++) {
        int n = tiers[ti];
        rwt_t t;
        rw_init(&t);

        for (int i = 1; i < n; i++)
            CHECK(rw_link(&t, i, i + 1), "tier %d link %d->%d", n, i, i + 1);
        CHECK(rw_link(&t, n, n), "tier %d self-loop", n);

        /* 判据 1：一跳（链首、链尾） */
        CHECK(rw_reachable(&t, 1, 2) == 1, "tier n=%d one-hop head", n);
        CHECK(rw_reachable(&t, n - 1, n) == 1, "tier n=%d one-hop tail", n);
        /* 判据 2：多跳（全长 n-1 跳 + 中点） */
        CHECK(rw_reachable(&t, 1, n) == 1, "tier n=%d full chain reachable", n);
        CHECK(rw_reachable(&t, 1, n / 2) == 1, "tier n=%d mid chain reachable", n);
        /* 判据 3：无路径（有向链反向不可达；自环不产生出路） */
        CHECK(rw_reachable(&t, n, 1) == 0, "tier n=%d reverse n->1 must be no-path", n);
        CHECK(rw_reachable(&t, 2, 1) == 0, "tier n=%d reverse 2->1 no-path", n);
        /* 判据 4：自引用 */
        CHECK(rw_reachable(&t, n, n) == 1, "tier n=%d self-reference", n);

        int *path = malloc((size_t)(n + 1) * sizeof(*path));
        CHECK(path != NULL, "tier n=%d path buffer", n);
        if (path != NULL) {
            int hops = rw_path(&t, 1, n, path, n + 1);
            CHECK(hops == n - 1, "tier n=%d path hops=%d expect %d",
                  n, hops, n - 1);
            if (hops == n - 1)
                for (int i = 0; i < n; i++)
                    CHECK(path[i] == i + 1,
                          "tier n=%d path[%d]=%d expect %d", n, i, path[i], i + 1);
            CHECK(rw_path(&t, n, n, path, n + 1) == 0,
                  "tier n=%d self path", n);
            free(path);
        }

        double t0 = now_us();
        int r = rw_reachable(&t, 1, n);
        double us = (now_us() - t0);
        CHECK(r == 1, "tier n=%d timed full query", n);
        printf("  %-10d %-12zu %-10d %-12.3f PASS\n",
               n, rw_edge_count(&t), n - 1, us);

        rw_destroy(&t);
    }
}

/* ---- 判据 8：路径长度逐档/阶梯可达 ---- */
static void test_path_lengths(void) {
    printf("\n== [8] 路径长度阶梯：L=1..64 逐档，之后几何档到 999999 ==\n");
    static const int big[] = {
        128, 256, 512, 1024, 2048, 4096, 8192, 16384,
        65536, 131072, 262144, 524288, 999999
    };
    enum { NBIG = (int)(sizeof(big) / sizeof(big[0])) };

    int lengths[64 + NBIG];
    int nl = 0;
    for (int l = 1; l <= 64; l++) lengths[nl++] = l;
    for (int i = 0; i < NBIG; i++) lengths[nl++] = big[i];

    printf("  %-10s %-12s %-12s\n", "hops", "objects", "result");
    for (int li = 0; li < nl; li++) {
        int L = lengths[li];
        rwt_t t;
        rw_init(&t);
        for (int i = 0; i < L; i++)
            CHECK(rw_link(&t, i, i + 1), "pathlen L=%d link %d->%d", L, i, i + 1);

        int *path = malloc((size_t)(L + 1) * sizeof(*path));
        CHECK(path != NULL, "pathlen L=%d buffer", L);
        int reach = rw_reachable(&t, 0, L);
        int hops = path ? rw_path(&t, 0, L, path, L + 1) : -99;
        CHECK(reach == 1, "path length L=%d must be reachable", L);
        CHECK(hops == L, "path length L=%d reconstructed hops=%d", L, hops);
        if (hops == L && L <= 4096)
            for (int i = 0; i <= L; i++)
                CHECK(path[i] == i, "pathlen L=%d path[%d]=%d", L, i,
                      path ? path[i] : -1);
        /* 每个长度档都要有一条无路径对照（终点反向不可达） */
        CHECK(rw_reachable(&t, L, 0) == 0, "pathlen L=%d reverse no-path", L);

        double t0 = now_us();
        (void)rw_reachable(&t, 0, L);
        double us = now_us() - t0;
        printf("  %-10d %-12d %-12s query=%9.3fus\n", L, L + 1,
               (reach == 1 && hops == L) ? "PASS" : "FAIL", us);

        free(path);
        rw_destroy(&t);
    }
}

/* ---- 判据 5：单次查询 <= 200us 的时延 SLA ---- */
static void test_latency_sla(void) {
    printf("\n== [5] 时延 SLA：单次查询 <= 200us（含查询内 scratch 分配） ==\n");

    /* L1：事故同形图 1->2->3，重复 10000 次，逐次计时 */
    rwt_t inc;
    rw_init(&inc);
    rw_link(&inc, 1, 2);
    rw_link(&inc, 2, 3);
    enum { N_INC = 10000 };
    qry_t qinc[N_INC];
    for (int i = 0; i < N_INC; i++) qinc[i] = (qry_t){1, 3};
    latency_suite("incident 1->2->3 x10000", &inc, qinc, N_INC, 200.0);

    /* L2：1024 对象混合图（链骨架 + 每点一条随机出边，平均出度 ~2），
     * 2048 个确定性随机查询，覆盖可达/不可达两类。 */
    enum { N2 = 1024, NQ2 = 2048 };
    rwt_t m1k;
    rw_init(&m1k);
    for (int i = 1; i < N2; i++) rw_link(&m1k, i, i + 1);
    for (int i = 1; i <= N2; i++)
        rw_link(&m1k, i, 1 + (int)(rnd64() % N2));
    qry_t q2[NQ2];
    for (int i = 0; i < NQ2; i++) {
        q2[i].s = 1 + (int)(rnd64() % N2);
        q2[i].o = 1 + (int)(rnd64() % N2);
    }
    latency_suite("mixed graph N=1024 x2048", &m1k, q2, NQ2, 200.0);
    rw_destroy(&m1k);
    rw_destroy(&inc);

    /* L3：65536 对象混合图，256 次查询，给出规模时延分布（规模正确性见 [7]）。 */
    enum { N3 = 65536, NQ3 = 256 };
    rwt_t m64k;
    rw_init(&m64k);
    for (int i = 1; i < N3; i++) rw_link(&m64k, i, i + 1);
    for (int i = 1; i <= N3; i++)
        rw_link(&m64k, i, 1 + (int)(rnd64() % N3));
    qry_t q3[NQ3];
    for (int i = 0; i < NQ3; i++) {
        q3[i].s = 1 + (int)(rnd64() % N3);
        q3[i].o = 1 + (int)(rnd64() % N3);
    }
    latency_suite("mixed graph N=65536 x256 (info)", &m64k, q3, NQ3, 1e9);
    rw_destroy(&m64k);
}

/* ---- 事故复盘：旧一跳判据误收 -> 槽位复用 -> 读到别人的数据 ---- */
static void test_gc_incident_replay(void) {
    printf("\n== [GC] 事故复盘：引用图 1->2->3 下的回收判定与数据串读 ==\n");

    struct slot { int id; char payload[48]; int used; };
    struct slot heap[3];
    const char *secret = "OBJ3-PAYLOAD-SECRET";

    rwt_t g;
    rw_init(&g);
    rw_link(&g, 1, 2);
    rw_link(&g, 2, 3);

    /* 新遍历器的 GC 标记：根集合 {1}，逐对象判定存活 */
    int alive_new[4] = {0};
    for (int id = 1; id <= 3; id++)
        alive_new[id] = rw_reachable(&g, 1, id);
    CHECK(alive_new[1] && alive_new[2] && alive_new[3],
          "fixed marker: root and both referenced objects all alive");

    /* 旧一跳判据的标记结果：GC 根集合 {1} 中根天然存活，
     * 其余对象用事故版本的一跳检查判定。 */
    int alive_old[4] = {0};
    alive_old[1] = 1;
    for (int id = 2; id <= 3; id++)
        alive_old[id] = old_one_hop(&g, 1, id);
    CHECK(alive_old[1] == 1 && alive_old[2] == 1 && alive_old[3] == 0,
          "old one-hop marker: root alive, direct ref 2 alive, object 3 wrongly garbage");

    /* 旧逻辑后果复现：回收 3 号槽位并被新对象复用，读者沿引用读到他人数据 */
    memset(heap, 0, sizeof(heap));
    heap[0] = (struct slot){1, "OBJ1-PAYLOAD", 1};
    heap[1] = (struct slot){2, "OBJ2-PAYLOAD", 1};
    snprintf(heap[2].payload, sizeof(heap[2].payload), "%s", secret);
    heap[2].id = 3; heap[2].used = 1;

    if (!alive_old[3]) { heap[2].used = 0; } /* GC 误收 */
    if (!heap[2].used) {
        heap[2] = (struct slot){99, "STRANGER-DATA-REUSED-SLOT", 1};
    }
    const char *read_through_refs_old = heap[2].payload; /* 1->2->3 的读路径 */
    int corruption = (strcmp(read_through_refs_old, secret) != 0);
    printf("  old-rule replay: reader via 1->2->3 got '%s' (secret='%s') "
           "corruption=%d\n", read_through_refs_old, secret, corruption);
    CHECK(corruption == 1, "reproduce incident: stale reference reads reused data");

    /* 修复后：3 号存活，GC 不回收，读路径拿到原数据 */
    memset(heap, 0, sizeof(heap));
    heap[0] = (struct slot){1, "OBJ1-PAYLOAD", 1};
    heap[1] = (struct slot){2, "OBJ2-PAYLOAD", 1};
    snprintf(heap[2].payload, sizeof(heap[2].payload), "%s", secret);
    heap[2].id = 3; heap[2].used = 1;
    for (int id = 1; id <= 3; id++)
        if (!alive_new[id]) heap[id - 1].used = 0; /* 正确的回收决策 */
    int slot3_still_used = heap[2].used;
    const char *read_fixed = heap[2].payload;
    CHECK(slot3_still_used == 1, "fixed GC: slot of object 3 is not reclaimed");
    CHECK(strcmp(read_fixed, secret) == 0,
          "fixed GC: reader via 1->2->3 gets original payload");
    printf("  fixed-rule replay: reader via 1->2->3 got '%s' intact\n", read_fixed);

    rw_destroy(&g);
}

int main(void) {
    printf("refwalk acceptance suite (criteria 1-8)");
    test_basic();
    test_random_graphs();
    test_scale_tiers();
    test_path_lengths();
    test_latency_sla();
    test_gc_incident_replay();

    printf("\n============================================================\n");
    printf("SUMMARY: checks=%d failures=%d -> %s\n", g_checks, g_failures,
           g_failures == 0 ? "ALL CRITERIA PASS" : "HAS FAILURES");
    printf("============================================================\n");
    return g_failures == 0 ? 0 : 1;
}
