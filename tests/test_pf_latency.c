#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include <stdio.h>
#include "pagefault.h"
#include "check.h"

/*
 * 条件 5：映射一次不超过五十纳秒。
 * 哈希查找 O(1)，分两条路径测：已映射页的去重快路径、空表上的新建插入。
 * 各取多轮最好值摊掉调度/冷缓存噪声。ASan/UBSan/TSan 会把每次访存放大数倍，
 * 纳秒级预算只在非插桩（plain/-O2）构建里强制，插桩构建只报告不判失败。
 */
#define FRAMES 16384
#define ITERS  (1024 * 1024)
#define ROUNDS 5
#define BUDGET_NS 50.0

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define INSTRUMENTED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define INSTRUMENTED 1
#else
#define INSTRUMENTED 0
#endif
#else
#define INSTRUMENTED 0
#endif

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

int main(void) {
    pft_t t;
    CHECK(pf_init_ex(&t, PF_4K, FRAMES) == PF_OK);
    for (int p = 0; p < FRAMES; p++) CHECK(pf_map(&t, (long)p * PF_4K) == PF_OK);

    /* 去重快路径：全部命中已映射页，取最好一轮 */
    double best_dup = 1e18;
    long acc = 0;
    for (int r = 0; r < ROUNDS; r++) {
        double s = now_ns();
        for (long i = 0; i < ITERS; i++) acc += pf_map(&t, (i % FRAMES) * PF_4K + 7);
        double ns = (now_ns() - s) / ITERS;
        if (ns < best_dup) best_dup = ns;
    }

    /* 新建插入：每轮一张空表顺序插入，纯测一次 pf_map 建立映射的开销 */
    double best_new = 1e18;
    for (int r = 0; r < ROUNDS; r++) {
        pft_t z;
        pf_init_ex(&z, PF_4K, FRAMES);
        double s = now_ns();
        for (int p = 0; p < FRAMES; p++) acc += pf_map(&z, (long)p * PF_4K);
        double ns = (now_ns() - s) / FRAMES;
        if (ns < best_new) best_new = ns;
        pf_destroy(&z);
    }
    (void)acc;

    printf("  duplicate-map best = %.1f ns, new-map best = %.1f ns (budget %.0f ns)%s\n",
           best_dup, best_new, BUDGET_NS, INSTRUMENTED ? " [sanitizer: report-only]" : "");
#if INSTRUMENTED
    printf("  (instrumented build skips the hard ns assertion)\n");
#else
    CHECK(best_dup <= BUDGET_NS);
    CHECK(best_new <= BUDGET_NS);
#endif

    pf_destroy(&t);
    CHECK_SUMMARY("pagefault-latency");
}
