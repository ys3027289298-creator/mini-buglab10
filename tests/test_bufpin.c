#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "bufpin.h"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SANITIZED 1
#endif
#endif
#ifndef SANITIZED
#define SANITIZED 0
#endif

static int fails = 0;
#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("FAIL: "); printf(__VA_ARGS__); putchar('\n'); fails++; } \
} while (0)

/* 指标 1/2/3/4：钉住的不换出；解除钉住后能换出；换出后 used=0；换出数 <= 请求数 */
static void test_size(size_t n) {
    bpt_t t;
    if (!bp_init(&t, n)) { printf("FAIL: bp_init(%zu)\n", n); fails++; return; }

    char *pinned = calloc(n, 1);
    size_t npin = 0;
    for (size_t i = 0; i < n; i++) {
        bp_pin(&t, i);                 /* 先钉上，标记为在用 */
        if (i % 3 != 0) { bp_unpin(&t, i); }   /* 2/3 解除钉住，可换出 */
        else { pinned[i] = 1; npin++; }
    }

    size_t requests = n, evicted = 0;
    for (size_t r = 0; r < requests; r++) {
        long i = bp_evict(&t);
        if (i < 0) break;
        CHECK((size_t)i < n, "n=%zu: evicted index %ld out of range", n, i);
        CHECK(!pinned[i], "n=%zu: pinned buffer %ld was evicted", n, i);
        CHECK(t.e[i].used == 0, "n=%zu: evicted buffer %ld still marked used", n, i);
        evicted++;
    }
    CHECK(evicted <= requests, "n=%zu: %zu evictions exceeded %zu requests", n, evicted, requests);
    CHECK(evicted == n - npin, "n=%zu: evicted %zu, expected %zu (unpinned)", n, evicted, n - npin);
    CHECK(bp_evict(&t) == -1, "n=%zu: evicted beyond unpinned set", n);

    /* 钉住的始终原样 */
    for (size_t i = 0; i < n; i++)
        if (pinned[i])
            CHECK(t.e[i].used && t.e[i].pinned, "n=%zu: pinned buffer %zu lost state", n, i);

    /* 解除钉住之后能换出 */
    for (size_t i = 0; i < n; i++)
        if (pinned[i]) bp_unpin(&t, i);
    size_t ev2 = 0;
    while (bp_evict(&t) >= 0) ev2++;
    CHECK(ev2 == npin, "n=%zu: after unpin evicted %zu, expected %zu", n, ev2, npin);

    free(pinned);
    bp_destroy(&t);
}

/* 指标 6：一万次换出，钉住的一个都没被换出 */
static void test_10k_evictions(void) {
    enum { N = 1000, NPIN = 100, ROUNDS = 10000 };
    bpt_t t;
    if (!bp_init(&t, N)) { printf("FAIL: bp_init(10k)\n"); fails++; return; }
    for (int i = 0; i < N; i++) bp_pin(&t, i);
    for (int i = NPIN; i < N; i++) bp_unpin(&t, i);   /* 前 NPIN 个保持钉住 */

    int done = 0;
    while (done < ROUNDS) {
        long i = bp_evict(&t);
        if (i < 0) {   /* 未钉住的换完了，重新投入使用再换 */
            for (int k = NPIN; k < N; k++) { bp_pin(&t, k); bp_unpin(&t, k); }
            continue;
        }
        CHECK(i >= NPIN, "10k: pinned buffer %ld evicted at round %d", i, done);
        bp_pin(&t, (size_t)i);        /* 重新投入使用 */
        bp_unpin(&t, (size_t)i);
        done++;
    }
    for (int i = 0; i < NPIN; i++)
        CHECK(t.e[i].used && t.e[i].pinned, "10k: pinned buffer %d lost state", i);
    bp_destroy(&t);
}

/* 指标 8：钉住数从 0 到缓冲数，每一档满足指标 1/2 */
static void test_pin_sweep(void) {
    enum { N = 256 };
    for (int npin = 0; npin <= N; npin++) {
        bpt_t t;
        if (!bp_init(&t, N)) { printf("FAIL: bp_init(sweep)\n"); fails++; return; }
        for (int i = 0; i < N; i++) bp_pin(&t, i);
        for (int i = npin; i < N; i++) bp_unpin(&t, i);
        int ev = 0;
        for (;;) {
            long i = bp_evict(&t);
            if (i < 0) break;
            CHECK(i >= npin, "sweep npin=%d: pinned buffer %ld evicted", npin, i);
            ev++;
        }
        CHECK(ev == N - npin, "sweep npin=%d: evicted %d, expected %d", npin, ev, N - npin);
        bp_destroy(&t);
    }
}

/* 指标 5：单次换出不超过 80ns（一百万缓冲，O(1) 链表头摘取） */
static void test_evict_latency(void) {
    enum { N = 1000000 };
    bpt_t t;
    if (!bp_init(&t, N)) { printf("FAIL: bp_init(latency)\n"); fails++; return; }
    for (int i = 0; i < N; i++) { bp_pin(&t, i); bp_unpin(&t, i); }

    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < N; i++) bp_evict(&t);
    clock_gettime(CLOCK_MONOTONIC, &b);
    double ns = (b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec);
    double per = ns / N;
    printf("bufpin: avg evict %.1f ns over %d evictions%s\n", per, N,
           SANITIZED ? " (sanitizer build, 80ns limit not enforced)" : "");
    if (!SANITIZED)
        CHECK(per < 80.0, "latency: avg evict %.1f ns exceeds 80 ns", per);
    bp_destroy(&t);
}

int main(void) {
    static const size_t sizes[] = { 8, 16, 64, 256, 4096, 65536, 1000000 };
    for (size_t s = 0; s < sizeof sizes / sizeof *sizes; s++)
        test_size(sizes[s]);          /* 指标 7：缓冲数 8..1M 每档满足 1-4 */
    test_10k_evictions();
    test_pin_sweep();
    test_evict_latency();

    if (fails) { printf("bufpin: %d check(s) FAILED\n", fails); return 1; }
    printf("bufpin: all checks passed\n");
    return 0;
}
