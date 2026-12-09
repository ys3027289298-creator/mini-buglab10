#include <stdio.h>
#include <string.h>
#include <time.h>
#include "allocmap.h"

/* 参考模型：独立的逐位实现，校验 am_free 的按字节清位结果 */
static unsigned char refbm[(AM + 7) / 8];

#define CHECK(cond) do { if (!(cond)) { printf("allocmap: FAIL line %d (AM=%d)\n", __LINE__, AM); return 1; } } while (0)

static int ref_bit(int i) { return (refbm[i / 8] >> (i % 8)) & 1; }
static int map_bit(const am_t *m, int i) { return (m->bm[i / 8] >> (i % 8)) & 1; }

static int ref_popcount(void) {
    int s = 0;
    for (int i = 0; i < AM; i++) s += ref_bit(i);
    return s;
}

/* 与修复后 am_free 相同的判界，逐位清，作为结果基准 */
static int ref_free(int from, int n) {
    if (from < 0 || n < 0 || (long long)from + n > AM) return 0;
    for (int k = 0; k < n; k++)
        refbm[(from + k) / 8] &= (unsigned char)~(1u << ((from + k) % 8));
    return 1;
}

/* 位图与参考模型逐位一致，且已用块数等于实际占位数 */
static int check_consistent(const am_t *m) {
    for (int i = 0; i < AM; i++)
        if (map_bit(m, i) != ref_bit(i)) {
            printf("allocmap: bit %d diverges (map=%d ref=%d)\n", i, map_bit(m, i), ref_bit(i));
            return 0;
        }
    if (am_used(m) != ref_popcount()) {
        printf("allocmap: used=%d but actual=%d\n", am_used(m), ref_popcount());
        return 0;
    }
    return 1;
}

/* 跑一次释放：返回值与参考实现对拍；合法则同步参考模型，非法则快照比对一位不动 */
static int exercise(am_t *m, int from, int n) {
    int expect_ok = (from >= 0 && n >= 0 && (long long)from + n <= AM);
    am_t before;
    memcpy(&before, m, sizeof(before));
    int got = am_free(m, from, n);
    CHECK(got == (expect_ok ? 1 : 0));
    if (expect_ok) {
        CHECK(ref_free(from, n) == 1);
        CHECK(check_consistent(m));
    } else {
        CHECK(memcmp(&before, m, sizeof(before)) == 0);
    }
    return 0;
}

int main(void) {
    am_t m;
    am_init(&m);
    memset(refbm, 0, sizeof(refbm));

    /* 回归：负起点（原缺陷现场，from=-4 释放 8 块）必须拒绝，位图保持全零 */
    CHECK(am_free(&m, -4, 8) == 0);
    CHECK(am_used(&m) == 0);
    CHECK(check_consistent(&m));

    /* 指标 1/2：负起点、负长度、越界长度的边界组合，任何 AM 档位都覆盖 */
    static const int bfrom[] = {-4, -1, 0, 1, 7, 8, AM - 8, AM - 1, AM};
    static const int blen[]  = {-1, 0, 1, 4, 8, AM, AM + 1};
    for (unsigned i = 0; i < sizeof(bfrom) / sizeof(bfrom[0]); i++)
        for (unsigned j = 0; j < sizeof(blen) / sizeof(blen[0]); j++)
            exercise(&m, bfrom[i], blen[j]);
    CHECK(check_consistent(&m));

    /* 小档位穷举所有 (from,n) 组合；大档位靠上面的边界矩阵加下面的随机压测 */
#if AM <= 4096
    for (int from = -1; from <= AM; from++)
        for (int n = 0; n <= AM + 2; n++)
            exercise(&m, from, n);
    CHECK(check_consistent(&m));
#endif

    /* 直接置满位图作为释放测试的初始态（避免大 AM 下 am_alloc 的 O(AM^2) 扫描） */
    memset(m.bm, 0xFF, sizeof(m.bm));
    memset(refbm, 0xFF, sizeof(refbm));
    CHECK(check_consistent(&m));
    CHECK(am_used(&m) == AM);

    /* 指标 3：释放后对应位被清、区间外一位不动；整图分段释放并与参考模型对拍 */
    for (int from = 0; from < AM; from += 7) {
        int n = AM - from < 7 ? AM - from : 7;
        CHECK(am_free(&m, from, n) == 1);
        CHECK(ref_free(from, n) == 1);
        for (int k = 0; k < n; k++) CHECK(map_bit(&m, from + k) == 0);
    }
    CHECK(check_consistent(&m));
    CHECK(am_used(&m) == 0);

    /* 指标 6：一万次随机释放，起点覆盖负值到越界，长度以小区间为主夹杂大越界值 */
    unsigned int seed = 1u;
    for (int round = 0; round < 10000; round++) {
        seed = seed * 1103515245u + 12345u;
        int from = (int)(seed % (unsigned)(AM + 7)) - 3;
        seed = seed * 1103515245u + 12345u;
        int n;
        if (round % 500 == 499) n = (int)(seed % (unsigned)(AM + 4)); /* 周期性大长度/越界 */
        else                    n = (int)(seed % 65u);                 /* 常用：64 块以内 */
        exercise(&m, from, n);
    }
    CHECK(check_consistent(&m));
    CHECK(am_used(&m) == 0);

    /* 原缺陷后果复现检验：填满-释放-重填，分配出的块号不得重复，已用数必须对得上 */
#if AM <= 4096
    enum { W = AM };
#else
    enum { W = 256 }; /* 大档位只在前窗做分配重叠检验，避免 O(AM^2) */
#endif
    am_init(&m);
    memset(refbm, 0, sizeof(refbm));
    {
        static char occupied[W];
        for (int i = 0; i < W; i++) {
            int p = am_alloc(&m, 1);
            CHECK(p == i);
            CHECK(occupied[p] == 0);
            occupied[p] = 1;
            refbm[p / 8] |= (unsigned char)(1u << (p % 8));
        }
        CHECK(check_consistent(&m));
        for (int from = 0; from < W; from += 13) {
            int n = W - from < 13 ? W - from : 13;
            CHECK(am_free(&m, from, n) == 1);
            CHECK(ref_free(from, n) == 1);
            for (int k = 0; k < n; k++) occupied[from + k] = 0;
        }
        CHECK(check_consistent(&m));
        CHECK(am_used(&m) == 0);
        for (int i = 0; i < W; i++) {
            int p = am_alloc(&m, 1);
            CHECK(p >= 0 && p < W);
            CHECK(occupied[p] == 0); /* 重复分配即原缺陷复现 */
            occupied[p] = 1;
        }
        CHECK(am_used(&m) == W);
    }

    /* 指标 5：单次释放耗时（同一字节内的热路径，反复清同一段，操作幂等） */
    {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int i = 0; i < 10000; i++) CHECK(am_free(&m, 8, 4) == 1);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9 +
                    (double)(t1.tv_nsec - t0.tv_nsec);
        printf("allocmap: am_free avg %.1f ns/op over 10000 calls (AM=%d)\n",
               ns / 10000.0, AM);
#if defined(__OPTIMIZE__) && !defined(__SANITIZE_ADDRESS__)
        CHECK(ns / 10000.0 < 30.0);
#endif
    }

    printf("allocmap: all checks passed (AM=%d)\n", AM);
    return 0;
}
