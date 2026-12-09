#include <stdio.h>
#include <time.h>
#include "chkretry.h"

static int fails;
#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } \
} while (0)

static unsigned rng = 12345;
static unsigned next_rand(void) { rng = rng * 1103515245u + 12345u; return rng >> 16; }

int main(void) {
    cr_t c;

    /* ① 第一次坏第二次好 -> 读成功 */
    cr_init(&c, 3);
    c.glitch = 1;
    CHECK(cr_read(&c) == 1, "transient-then-good should succeed");
    CHECK(cr_tries(&c) == 2, "transient-then-good should take 2 tries, got %d", cr_tries(&c));

    /* ② 连续 max 次都坏 -> 判失败 */
    cr_init(&c, 3);
    c.bad = 1;
    CHECK(cr_read(&c) == 0, "permanently bad block should fail");
    CHECK(cr_tries(&c) == 3, "bad block should be tried max=3 times, got %d", cr_tries(&c));

    /* ③+⑦ 设定次数 max 从 1 到 9：每档都满足 重试≤max、坏块判坏、好块判好 */
    for (int max = 1; max <= 9; max++) {
        cr_init(&c, max);
        c.bad = 1;
        CHECK(cr_read(&c) == 0, "max=%d: bad block should fail", max);
        CHECK(cr_tries(&c) == max, "max=%d: bad block tries=%d, want %d", max, cr_tries(&c), max);
        CHECK(cr_tries(&c) <= max, "max=%d: tries %d exceeds max", max, cr_tries(&c));

        cr_init(&c, max);
        c.glitch = max - 1;              /* 前 max-1 次瞬时坏，第 max 次好 */
        CHECK(cr_read(&c) == 1, "max=%d: glitch-then-good should succeed", max);
        CHECK(cr_tries(&c) <= max, "max=%d: good block tries %d exceeds max", max, cr_tries(&c));
    }

    /* ④ 重试一次不超过 200us：最坏情况（坏块，max=9）测每次重试耗时 */
    {
        struct timespec a, b;
        long long total_ns = 0;
        int iters = 100000;
        cr_init(&c, 9);
        c.bad = 1;
        clock_gettime(CLOCK_MONOTONIC, &a);
        for (int i = 0; i < iters; i++) { c.tries = 0; cr_read(&c); }
        clock_gettime(CLOCK_MONOTONIC, &b);
        total_ns = (b.tv_sec - a.tv_sec) * 1000000000ll + (b.tv_nsec - a.tv_nsec);
        long long per_retry_ns = total_ns / iters / 9;
        CHECK(per_retry_ns < 200000, "per-retry cost %lldns exceeds 200us", per_retry_ns);
        printf("per-retry cost: %lld ns (limit 200000 ns)\n", per_retry_ns);
    }

    /* ⑤ 一万次读之后误判率为零（max=3，好坏块混合，好块带瞬时故障） */
    {
        int misjudged = 0;
        for (int i = 0; i < 10000; i++) {
            int is_bad = (next_rand() % 4) == 0;   /* 25% 坏块 */
            cr_init(&c, 3);
            c.bad = is_bad;
            c.glitch = is_bad ? 0 : (int)(next_rand() % 2); /* 好块可能瞬时坏一次 */
            int ok = cr_read(&c);
            if (ok == is_bad) misjudged++;          /* 好块判坏或坏块判好 */
        }
        CHECK(misjudged == 0, "10000 reads: %d misjudged, want 0", misjudged);
        printf("10000 reads: misjudged=%d\n", misjudged);
    }

    /* ⑥ 坏块比例从 0 到 0.5：每一档好块都读成功、坏块都判失败 */
    for (int pct = 0; pct <= 50; pct += 5) {
        int n = 2000, bad_n = n * pct / 100, misjudged = 0;
        for (int i = 0; i < n; i++) {
            int is_bad = i < bad_n;
            cr_init(&c, 3);
            c.bad = is_bad;
            c.glitch = is_bad ? 0 : 1;              /* 好块第一次瞬时坏 */
            int ok = cr_read(&c);
            if (ok == is_bad) misjudged++;
        }
        CHECK(misjudged == 0, "bad ratio %d%%: %d misjudged, want 0", pct, misjudged);
    }
    printf("bad-ratio sweep 0%%..50%%: all reads judged correctly\n");

    if (fails) { printf("chkretry: %d check(s) FAILED\n", fails); return 1; }
    printf("chkretry: all checks passed\n");
    return 0;
}
