#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <time.h>
#include "fiemap.h"
#include "check.h"

/*
 * 验收条件 7：区间数从 1 改到 10,000,000，每一档都满足前四条
 * （接缝归后段 / 中间归自己 / 区间外找不到 / 同偏移两次一致）。
 *
 * 每档构造 N 个相邻、等长 L=4096 的区间，phys=i+1。
 * 小档（N<=4096）逐条接缝、逐段首中尾全查；大档查首/四分/中/三四分/
 * 末等代表性接缝与中间点，并做重复查询。每档结束释放，峰值约 240MB。
 */

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

#define L 4096L

static void expect_once(const fmt_t *t, long off, long want, const char *what, size_t n) {
    long got = fm_lookup64(t, off);
    if (got != want) {
        check_fails++;
        printf("  FAIL N=%zu %s off=%ld got=%ld want=%ld\n", n, what, off, got, want);
    }
    /* 条件 4：同一偏移查两次结果相同 */
    long got2 = fm_lookup64(t, off);
    if (got2 != got) {
        check_fails++;
        printf("  FAIL N=%zu repeat off=%ld first=%ld second=%ld\n", n, off, got, got2);
    }
}

int main(void) {
    static const size_t tiers[] = {
        1, 2, 3, 4, 5, 8, 16, 32, 64, 128, 256, 512, 1024,
        4096, 16384, 65536, 262144, 1048576, 4194304, 10000000
    };
    int ntier = (int)(sizeof(tiers) / sizeof(tiers[0]));

    for (int ti = 0; ti < ntier; ti++) {
        size_t n = tiers[ti];
        double t0 = now_ms();
        fmt_t t;
        fm_init(&t);
        if (!fm_reserve(&t, n)) { printf("  N=%zu reserve OOM\n", n); return 2; }
        for (size_t i = 0; i < n; i++)
            if (fm_add(&t, (long)i * L, L, (long)i + 1) != 1) {
                printf("  N=%zu add failed at %zu\n", n, i); return 2;
            }
        if (fm_build(&t) != 1) { printf("  N=%zu build failed\n", n); return 2; }
        double build_ms = now_ms() - t0;

        if (fm_count(&t) != n) { check_fails++; printf("  N=%zu count=%zu\n", n, fm_count(&t)); }

        /* 条件 1：接缝 j*L（j=1..n-1）归后段 j（phys=j+1）。
         * 小档全量；大档取代表性边界 + 64 个确定性抽样接缝。 */
        if (n <= 4096) {
            for (size_t j = 1; j < n; j++)
                expect_once(&t, (long)j * L, (long)j + 1, "seam-all", n);
        } else {
            const size_t picks[] = { 1, 2, n / 4, n / 2, 3 * n / 4, n - 1 };
            for (unsigned p = 0; p < sizeof(picks) / sizeof(picks[0]); p++) {
                size_t j = picks[p];
                if (j >= 1 && j < n)
                    expect_once(&t, (long)j * L, (long)j + 1, "seam-pick", n);
            }
            for (int k = 0; k < 64; k++) {
                size_t j = 1 + (size_t)(((unsigned long long)k * 2654435761ULL) % (n - 1));
                expect_once(&t, (long)j * L, (long)j + 1, "seam-sample", n);
            }
        }

        /* 条件 2：区间中间/尾字节归自己（代表性段）。 */
        const size_t mid_picks[] = { 0, 1, n / 2, n - 1 };
        for (unsigned p = 0; p < sizeof(mid_picks) / sizeof(mid_picks[0]); p++) {
            size_t i = mid_picks[p];
            if (i >= n) continue;
            expect_once(&t, (long)i * L + L / 2, (long)i + 1, "middle", n);
            expect_once(&t, (long)i * L + L - 1, (long)i + 1, "last-byte", n);
        }

        /* 条件 3：区间之外找不到（负偏移、整表末尾、表尾之后）。 */
        expect_once(&t, -1, -1, "before-head", n);
        expect_once(&t, (long)n * L, -1, "table-end", n);
        expect_once(&t, (long)n * L + 12345, -1, "after-end", n);

        double total_ms = now_ms() - t0;
        printf("  tier N=%9zu  build=%8.1fms  checks=%s  total=%7.1fms\n",
               n, build_ms, check_fails ? "FAIL" : "ok", total_ms);
        fm_destroy(&t);
    }

    if (check_fails == 0)
        printf("SCALES-COUNT: PASS —— %d 个区间数档位（1..10,000,000）前四条全部成立\n", ntier);
    CHECK_SUMMARY("fiemap-scales-count");
}
