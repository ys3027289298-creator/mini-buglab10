#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "fiemap.h"
#include "check.h"

/*
 * 验收条件 6：一百万个随机偏移里没有一次归错区间。
 *
 * 主表：N=200,000 个相邻区间，长度由确定性 xorshift 生成（1..1MiB 不等），
 * 覆盖一个约 1e11 字节的逻辑空间。每个随机偏移用【测试自带的独立预言机】
 * （在边界数组上单独写一遍 upper_bound + 半开判定）求期望区间，
 * 再与库 fm_lookup64 的物理块对照。随机流中按 1/8 概率强制取接缝偏移，
 * 保证接缝样本量；其余为均匀随机偏移。另对 50 段小表做逐字节穷尽核对
 * （暴力扫描预言机），覆盖每一条接缝的每一个字节。
 */

static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;
static uint64_t xr64(void) {
    uint64_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

/* 独立预言机：边界数组 b[i]=第 i 段起点，lens[i]=长度。返回期望段下标，-1=未命中。 */
static long oracle_index(const long *b, size_t n, const long *lens, long off) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (b[m] <= off) lo = m + 1;
        else hi = m;
    }
    if (lo == 0) return -1;
    size_t i = lo - 1;
    if (off - b[i] >= lens[i]) return -1;
    return (long)i;
}

static long brute_index(const fment_t *e, size_t n, long off) {
    for (size_t i = 0; i < n; i++)
        if (off >= e[i].start && off - e[i].start < e[i].len) return (long)i;
    return -1;
}

#define RANDOM_N 1000000
#define BIG_N    200000

int main(void) {
    /* ---------- 主表：随机长度相邻区间 ---------- */
    long *lens = (long *)malloc((size_t)BIG_N * sizeof(long));
    long *bnd = (long *)malloc((size_t)(BIG_N + 1) * sizeof(long));
    if (!lens || !bnd) { printf("OOM\n"); return 2; }

    rng_state = 0x5EED1234ABCDULL;
    bnd[0] = 0;
    for (size_t i = 0; i < BIG_N; i++) {
        lens[i] = 1 + (long)(xr64() % (1UL << 20)); /* 1 .. 1048576 */
        bnd[i + 1] = bnd[i] + lens[i];
    }
    long total = bnd[BIG_N];

    fmt_t t;
    fm_init(&t);
    if (!fm_reserve(&t, BIG_N)) { printf("reserve OOM\n"); return 2; }
    for (size_t i = 0; i < BIG_N; i++)
        CHECK(fm_add(&t, bnd[i], lens[i], (long)i + 1) == 1); /* phys = 下标+1 */
    CHECK(fm_build(&t) == 1);
    CHECK(fm_count(&t) == BIG_N);

    long mismatches = 0;
    long seam_hits = 0, middle_hits = 0;
    long first_bad_off = 0, first_bad_got = -999, first_bad_exp = -999;

    rng_state = 0xC0FFEE42ULL;
    for (long q = 0; q < RANDOM_N; q++) {
        long off;
        if ((xr64() & 7) == 0) {
            /* 强制随机选一条接缝：off = bnd[j], j in [1, BIG_N-1] */
            size_t j = 1 + (size_t)(xr64() % (BIG_N - 1));
            off = bnd[j];
            seam_hits++;
        } else {
            off = (long)(xr64() % (uint64_t)total);
            /* 判断是否落在某段中部（非接缝）——仅统计用 */
            long idx = oracle_index(bnd, BIG_N, lens, off);
            if (idx >= 0 && off != bnd[idx]) middle_hits++;
        }

        long exp_idx = oracle_index(bnd, BIG_N, lens, off);
        long exp_phys = exp_idx >= 0 ? exp_idx + 1 : -1;
        long got = fm_lookup64(&t, off);

        /* 预言机在接缝 off=bnd[j] 上的 upper_bound 同样选后段 j，
         * 因此 got != exp_phys 这一条比较已同时覆盖接缝归属。 */
        if (got != exp_phys) {
            if (mismatches == 0) {
                first_bad_off = off; first_bad_got = got; first_bad_exp = exp_phys;
            }
            mismatches++;
        }

        /* 确定性：每 1000 次抽查一次重复查询 */
        if ((q % 1000) == 0)
            CHECK(fm_lookup64(&t, off) == got);
    }

    printf("  random-1M: queries=%d seam_forced=%ld middle_sample=%ld total_range=%ld\n",
           RANDOM_N, seam_hits, middle_hits, total);
    if (mismatches == 0)
        printf("  RANDOM-1M: PASS —— %d 个随机偏移零归错（含 %ld 个强制接缝）\n",
               RANDOM_N, seam_hits);
    else
        printf("  RANDOM-1M: FAIL mismatches=%ld first off=%ld got=%ld expect=%ld\n",
               mismatches, first_bad_off, first_bad_got, first_bad_exp);
    CHECK(mismatches == 0);

    fm_destroy(&t);
    free(lens);
    free(bnd);

    /* ---------- 小表逐字节穷尽：50 段、每段 1..20 字节 ---------- */
    fmt_t s;
    fm_init(&s);
    long pos = 0;
    rng_state = 0x1234;
    for (int i = 0; i < 50; i++) {
        long l = 1 + (long)(xr64() % 20);
        CHECK(fm_add(&s, pos, l, 1000 + i) == 1);
        pos += l;
    }
    CHECK(fm_build(&s) == 1);
    size_t exhaustive_bad = 0;
    for (long off = 0; off < pos; off++) {
        long exp_i = brute_index(s.e, s.n, off); /* 直接读有序数组；构建后即起点序 */
        long exp_phys = exp_i >= 0 ? s.e[exp_i].phys : -1;
        long got = fm_lookup64(&s, off);
        if (got != exp_phys) {
            exhaustive_bad++;
            if (exhaustive_bad <= 3)
                printf("  exhaustive mismatch off=%ld got=%ld exp=%ld\n", off, got, exp_phys);
        }
    }
    CHECK(fm_lookup64(&s, pos) == -1);
    CHECK(fm_lookup64(&s, pos + 1) == -1);
    printf("  exhaustive: %ld bytes across 50 segments, bad=%zu\n", pos, exhaustive_bad);
    CHECK(exhaustive_bad == 0);
    fm_destroy(&s);

    CHECK_SUMMARY("fiemap-random-1m");
}
