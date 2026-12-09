/*
 * refwalk_bench.c —— 判据 5（单次查询 <= 200us）的 -O2 时延基准。
 *
 * 与 tests/test_refwalk.c 的区别：本程序直接以 -O2 编译 src/refwalk.c，
 * 不带 ASan/UBSan，对应服务端实际运行形态；逐次计时包含
 * rw_reachable 内部的 visited 位图与栈分配。
 *
 * 构建/运行：make bench-refwalk
 * 建议在空闲机器上用 taskset 固定单核采集：
 *   taskset -c 0 ./build/bench/refwalk_bench
 *
 * 同时采集 wall（CLOCK_MONOTONIC，服务端真实等待）与
 * cpu（CLOCK_THREAD_CPUTIME_ID，遍历代码自身成本，不受抢占毛刺影响）。
 * 门限：SLA 工作负载 wall 的 min/p50 <= 200us，且 cpu 最大值 <= 200us。
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "refwalk.h"

#define RW_SLA_US 200.0

static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

/* 线程 CPU 时间：进程被抢占等待时不计入，反映遍历代码本身的执行成本。 */
static double now_cpu_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

static uint64_t g_rng = 0x525742454e434831ULL; /* "RWBENCH1" */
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

/* 返回 0 表示 SLA 门限通过（gate=1 时）。 */
static int run_suite(const char *name, const rwt_t *t,
                     const qry_t *qs, size_t nq, int gate) {
    for (size_t i = 0; i < 2000; i++)
        (void)rw_reachable(t, qs[i % nq].s, qs[i % nq].o);

    double *samp = malloc(nq * sizeof(*samp));
    double *sorted = malloc(nq * sizeof(*samp));
    double *csamp = malloc(nq * sizeof(*csamp));
    double *csorted = malloc(nq * sizeof(*csorted));
    if (samp == NULL || sorted == NULL || csamp == NULL || csorted == NULL) {
        printf("  [BENCH] %s: allocation failed\n", name);
        free(samp); free(sorted); free(csamp); free(csorted);
        return 1;
    }

    double mn = 1e18, mx = 0.0, sum = 0.0;
    double cmx = 0.0, csum = 0.0;
    size_t over = 0;
    for (size_t i = 0; i < nq; i++) {
        double w0 = now_us(), c0 = now_cpu_us();
        int r = rw_reachable(t, qs[i].s, qs[i].o);
        double c1 = now_cpu_us(), w1 = now_us();
        double dt = w1 - w0;
        double cdt = c1 - c0;
        (void)r;
        samp[i] = dt;
        csamp[i] = cdt;
        if (dt < mn) mn = dt;
        if (dt > mx) mx = dt;
        if (cdt > cmx) cmx = cdt;
        sum += dt;
        csum += cdt;
        if (dt > RW_SLA_US) over++;
    }
    memcpy(sorted, samp, nq * sizeof(*samp));
    memcpy(csorted, csamp, nq * sizeof(*csamp));
    qsort(sorted, nq, sizeof(*sorted), cmp_double);
    qsort(csorted, nq, sizeof(*csorted), cmp_double);

    double p50 = sorted[nq / 2];
    double p99 = sorted[(size_t)((double)(nq - 1) * 0.99)];
    double cp50 = csorted[nq / 2];
    double cp99 = csorted[(size_t)((double)(nq - 1) * 0.99)];
    int ok = (mn <= RW_SLA_US && p50 <= RW_SLA_US);
    /* CPU 时间是代码自身成本： gated 工作负载要求最慢一次也不超过 200us。 */
    int cpu_ok = (cmx <= RW_SLA_US);

    printf("  %-30s n=%6zu wall min=%8.4f p50=%8.4f p99=%9.4f "
           "max=%10.4f over200=%zu\n",
           name, nq, mn, p50, p99, mx, over);
    printf("  %-30s        cpu min=%8.4f p50=%8.4f p99=%9.4f "
           "max=%10.4f avg=%8.4f %s\n",
           "", csorted[0], cp50, cp99, cmx, csum / (double)nq,
           cpu_ok ? "cpu-max<=200 PASS" : "cpu-max>200 FAIL");
    if (gate)
        printf("  => SLA200us wall(min&p50)=%s ; cpu-max=%s\n",
               ok ? "PASS" : "FAIL", cpu_ok ? "PASS" : "FAIL");
    else
        printf("  (info, no gate)\n");

    free(samp);
    free(sorted);
    free(csamp);
    free(csorted);
    return (gate && (!ok || !cpu_ok)) ? 1 : 0;
}

/* 长链全长查询在各对象规模下的最优单次延迟（best of 5）。 */
static void chain_scale_table(void) {
    static const int tiers[] = {
        8, 64, 256, 1024, 4096, 16384, 65536, 262144, 524288, 1000000
    };
    enum { NT = (int)(sizeof(tiers) / sizeof(tiers[0])) };
    printf("\n  chain full-path query, best of 5 (includes scratch alloc):\n");
    printf("  %-12s %-12s %-14s\n", "objects", "hops", "best_us");
    for (int ti = 0; ti < NT; ti++) {
        int n = tiers[ti];
        rwt_t t;
        rw_init(&t);
        for (int i = 1; i < n; i++) rw_link(&t, i, i + 1);
        rw_link(&t, n, n);

        double best = 1e18;
        int r = 0;
        for (int rep = 0; rep < 5; rep++) {
            double t0 = now_us();
            r = rw_reachable(&t, 1, n);
            double dt = now_us() - t0;
            if (dt < best) best = dt;
        }
        printf("  %-12d %-12d %-14.3f reach=%d\n", n, n - 1, best, r);
        rw_destroy(&t);
    }
}

int main(void) {
    int rc = 0;
    printf("refwalk latency benchmark (-O2, C11), SLA gate = %.0fus\n",
           RW_SLA_US);

    /* L1：事故同形图 1->2->3，20000 次同一两跳查询 */
    rwt_t inc;
    rw_init(&inc);
    rw_link(&inc, 1, 2);
    rw_link(&inc, 2, 3);
    enum { N_INC = 20000 };
    qry_t qinc[N_INC];
    for (int i = 0; i < N_INC; i++) qinc[i] = (qry_t){1, 3};
    rc |= run_suite("incident 1->2->3", &inc, qinc, N_INC, 1);
    rw_destroy(&inc);

    /* L2：1024 对象混合图（链骨架 + 每点一条随机出边），8192 随机查询 */
    enum { N2 = 1024, NQ2 = 8192 };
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
    rc |= run_suite("mixed N=1024 random pairs", &m1k, q2, NQ2, 1);
    rw_destroy(&m1k);

    /* L3：4096 对象混合图，4096 查询，仅观察规模时延 */
    enum { N3 = 4096, NQ3 = 4096 };
    rwt_t m4k;
    rw_init(&m4k);
    for (int i = 1; i < N3; i++) rw_link(&m4k, i, i + 1);
    for (int i = 1; i <= N3; i++)
        rw_link(&m4k, i, 1 + (int)(rnd64() % N3));
    qry_t q3[NQ3];
    for (int i = 0; i < NQ3; i++) {
        q3[i].s = 1 + (int)(rnd64() % N3);
        q3[i].o = 1 + (int)(rnd64() % N3);
    }
    rc |= run_suite("mixed N=4096 random pairs", &m4k, q3, NQ3, 0);
    rw_destroy(&m4k);

    chain_scale_table();

    printf("\nbench-refwalk result: %s (rc=%d)\n",
           rc == 0 ? "SLA PASS" : "SLA FAIL", rc);
    return rc;
}
