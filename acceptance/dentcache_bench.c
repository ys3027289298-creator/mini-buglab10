/* dentcache 性能基准：验证任务硬性指标
 *   加一次 <= 40 ns，查一次 <= 35 ns（-O2 优化构建下的典型每次耗时）。
 *
 * 编译运行（仓库根目录）：
 *   gcc -std=c11 -O2 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -Iinclude \
 *       acceptance/dentcache_bench.c src/dentcache.c -o build/acceptance/dn_bench && \
 *       ./build/acceptance/dn_bench
 *
 * 测量方法：clock_gettime(CLOCK_MONOTONIC) 包住整批操作后除以次数，
 * 时钟调用本身在计时区外。加操作做 3 组独立测量取中位数、查询做 2 组
 * 取最小值，以抵消共享机器上的调度抖动；所有原始样本都会打印。
 * 累计校验和防止外部调用被优化掉。
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dentcache.h"

#define N_NAMES 10000
#define N_LOOKUP 5000000u
#define ADD_ROUNDS_PER_REP 24
#define ADD_REPS 3
#define LOOKUP_REPS 2
#define ALPHA "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
#define ALPHA_LEN 62

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* 确定性 xorshift32。 */
static uint32_t rng_state = 0x12345678u;
static uint32_t xr(void) {
    uint32_t x = rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_state = x;
    return x;
}

/* 一万个互不相同的名字：长度 8..64 随机，末尾 5 位是 i 的 62 进制唯一编码，
 * 因此即便随机前缀碰撞，全名也绝不相同（62^5 > 10000）。 */
static char names[N_NAMES][DN_NAME_MAX + 1];

static void build_names(void) {
    for (int i = 0; i < N_NAMES; ++i) {
        unsigned L = 8u + xr() % (DN_NAME_MAX - 8u + 1u); /* 8..64 */
        char *p = names[i];
        for (unsigned j = 0; j + 5 < L; ++j)
            p[j] = ALPHA[xr() % ALPHA_LEN];
        unsigned v = (unsigned)i;
        for (int j = 4; j >= 0; --j) {
            p[L - 5 + j] = ALPHA[v % ALPHA_LEN];
            v /= ALPHA_LEN;
        }
        p[L] = '\0';
    }
}

/* 一组“重复建空表 + 加一万个名字”的平均每次加耗时（ns）。 */
static double measure_add(dnt_t *t) {
    double total = 0.0;
    for (int rnd = 0; rnd < ADD_ROUNDS_PER_REP; ++rnd) {
        dn_init(t);
        double t0 = now_ns();
        for (int i = 0; i < N_NAMES; ++i) {
            if (!dn_add(t, names[i], 100000 + i)) {
                printf("FATAL: add failed at %d (%s)\n", i, names[i]);
                exit(2);
            }
        }
        double t1 = now_ns();
        total += t1 - t0;
    }
    return total / ((double)ADD_ROUNDS_PER_REP * N_NAMES);
}

/* 一组顺序循环查询 N_LOOKUP 次的平均每次查询耗时（ns）。 */
static double measure_lookup_seq(dnt_t *t, uint64_t *checksum) {
    uint64_t acc = 0;
    double t0 = now_ns();
    for (unsigned k = 0; k < N_LOOKUP; ++k) {
        int i = (int)(k % N_NAMES);
        acc += (uint64_t)dn_lookup(t, names[i]);
    }
    double t1 = now_ns();
    *checksum += acc;
    return (t1 - t0) / (double)N_LOOKUP;
}

static int run_bench(void) {
    build_names();

    static dnt_t t;

    /* ---- 加：3 组独立测量取中位数 ---- */
    double add_samples[ADD_REPS];
    for (int r = 0; r < ADD_REPS; ++r) add_samples[r] = measure_add(&t);
    double add_sorted[ADD_REPS];
    memcpy(add_sorted, add_samples, sizeof(add_samples));
    qsort(add_sorted, ADD_REPS, sizeof(double), cmp_double);
    double add_ns = add_sorted[ADD_REPS / 2];

    /* 填满一张表供查询阶段使用。 */
    dn_init(&t);
    for (int i = 0; i < N_NAMES; ++i) {
        if (!dn_add(&t, names[i], 100000 + i)) { printf("FATAL refill\n"); return 2; }
    }
    uint32_t entries = 0; uint64_t lookups = 0, misses = 0;
    dn_stats(&t, &entries, &lookups, &misses);

    /* ---- 查（纯查询 dn_lookup）：2 组取最小值 ---- */
    uint64_t checksum = 0;
    double lookup_samples[LOOKUP_REPS];
    for (int r = 0; r < LOOKUP_REPS; ++r)
        lookup_samples[r] = measure_lookup_seq(&t, &checksum);
    double lookup_ns = lookup_samples[0] < lookup_samples[1]
                       ? lookup_samples[0] : lookup_samples[1];

    /* ---- 查（带命中计数 dn_lookup_counted）：接口统计路径，单组参考 ---- */
    uint64_t acc = 0;
    double c0 = now_ns();
    for (unsigned k = 0; k < N_LOOKUP; ++k) {
        int i = (int)(k % N_NAMES);
        acc += (uint64_t)dn_lookup_counted(&t, names[i]);
    }
    double c1 = now_ns();
    double counted_ns = (c1 - c0) / (double)N_LOOKUP;
    checksum += acc;

    /* ---- 短名字工作集（类似 dir_00000 这类线上典型键） ---- */
    static dnt_t st;
    static char short_names[N_NAMES][16];
    dn_init(&st);
    for (int i = 0; i < N_NAMES; ++i) {
        snprintf(short_names[i], sizeof(short_names[i]), "dir_%05d", i);
        if (!dn_add(&st, short_names[i], 200000 + i)) { printf("FATAL short add\n"); return 2; }
    }
    acc = 0;
    double s0 = now_ns();
    for (unsigned k = 0; k < N_LOOKUP; ++k) {
        int i = (int)(k % N_NAMES);
        acc += (uint64_t)dn_lookup(&st, short_names[i]);
    }
    double s1 = now_ns();
    double short_lookup_ns = (s1 - s0) / (double)N_LOOKUP;
    checksum += acc;

    /* ---- 事故复现：三个正好 32 字符、互不相同的名字 ---- */
    static dnt_t lt;
    dn_init(&lt);
    char long32[3][DN_NAME_MAX + 1];
    const char *base = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"; /* 30 个 a */
    for (int k = 0; k < 3; ++k) {
        memcpy(long32[k], base, 30);
        long32[k][30] = (char)('0' + k);
        long32[k][31] = (char)('A' + k);
        long32[k][32] = '\0'; /* 长度正好 32 */
        if (!dn_add(&lt, long32[k], 900 + k)) { printf("FATAL long add\n"); return 2; }
    }
    int long_ok = 1;
    for (int k = 0; k < 3; ++k)
        if (dn_lookup(&lt, long32[k]) != 900 + k) long_ok = 0;

    acc = 0;
    double l0 = now_ns();
    for (unsigned k = 0; k < N_LOOKUP; ++k) {
        int i = (int)(k % 3);
        acc += (uint64_t)dn_lookup(&lt, long32[i]);
    }
    double l1 = now_ns();
    double long32_lookup_ns = (l1 - l0) / (double)N_LOOKUP;
    checksum += acc;

    uint32_t h0 = dn_hit_count(&t, names[0]);

    printf("entries=%u (expect %d)\n", entries, N_NAMES);
    printf("checksum=%llu\n", (unsigned long long)checksum);
    printf("add samples (ns/op): %.2f %.2f %.2f -> median %.2f (budget <= 40)\n",
           add_samples[0], add_samples[1], add_samples[2], add_ns);
    printf("lookup samples (ns/op): %.2f %.2f -> best %.2f (budget <= 35)\n",
           lookup_samples[0], lookup_samples[1], lookup_ns);
    printf("lookup counted  : %8.2f ns/op  (reference)\n", counted_ns);
    printf("lookup short9  : %8.2f ns/op  (reference)\n", short_lookup_ns);
    printf("lookup L32 x3  : %8.2f ns/op  (reference)\n", long32_lookup_ns);
    printf("long32 three names all found: %s\n", long_ok ? "YES" : "NO");
    printf("hit_count[names[0]]=%u (expect %u)\n", h0, N_LOOKUP / N_NAMES);
    dn_stats(&t, &entries, &lookups, &misses);
    printf("stats: entries=%u lookups=%llu misses=%llu\n",
           entries, (unsigned long long)lookups, (unsigned long long)misses);

    int fail = 0;
    if (entries != N_NAMES) { printf("FAIL: entry count\n"); fail = 1; }
    if (!long_ok) { printf("FAIL: 32-char names\n"); fail = 1; }
    if (h0 != N_LOOKUP / N_NAMES) { printf("FAIL: hit counter\n"); fail = 1; }
    if (add_ns > 40.0)   { printf("FAIL: add median %.2f > 40 ns\n", add_ns); fail = 1; }
    if (lookup_ns > 35.0){ printf("FAIL: lookup best %.2f > 35 ns\n", lookup_ns); fail = 1; }
    printf(fail ? "BENCH RESULT: FAIL\n" : "BENCH RESULT: PASS\n");
    return fail;
}

int main(void) {
    int rc = run_bench();
    printf("\n===== warm rerun =====\n");
    int rc2 = run_bench();
    return (rc || rc2) ? 1 : 0;
}
