#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef BENCH
#include <time.h>
#endif
#include "iopoller.h"

static ipt_t T;
static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                 \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
            fails++;                                                    \
        }                                                               \
    } while (0)

/* 就绪一次只取一次：第一次取到，其后不再出现，就绪计数归零。 */
static void t_ready_once(void) {
    int fds[IP_MAX];
    ip_init(&T);
    CHECK(ip_add(&T, 3) == 1, "add fd 3");
    CHECK(ip_ready_count(&T) == 1, "ready count before poll = %d", ip_ready_count(&T));
    int r1 = ip_poll(&T, fds, IP_MAX);
    CHECK(r1 == 1 && fds[0] == 3, "round1=%d (expect 1)", r1);
    int r2 = ip_poll(&T, fds, IP_MAX);
    CHECK(r2 == 0, "round2=%d (expect 0)", r2);
    CHECK(ip_ready_count(&T) == 0, "ready count after poll = %d", ip_ready_count(&T));
    int r3 = ip_poll(&T, fds, IP_MAX);
    CHECK(r3 == 0, "round3=%d (expect 0)", r3);
}

/* 注册三个描述符：只就绪一次，三次轮询后不再出现，而不是三个一直在。 */
static void t_three_registered(void) {
    int fds[IP_MAX];
    ip_init(&T);
    for (int i = 0; i < 3; i++) CHECK(ip_add(&T, 10 + i) == 1, "add %d", 10 + i);
    int r1 = ip_poll(&T, fds, IP_MAX);
    CHECK(r1 == 3, "round1=%d (expect 3)", r1);
    CHECK(ip_ready_count(&T) == 0, "ready count after = %d", ip_ready_count(&T));
    for (int k = 0; k < 10000; k++) {
        int n = ip_poll(&T, fds, IP_MAX);
        CHECK(n == 0, "round %d still got %d", k + 2, n);
        if (n) break;
    }
}

/* 连续取一万次，同一描述符最多出现一次。 */
static void t_ten_thousand(void) {
    int fds[IP_MAX];
    ip_init(&T);
    CHECK(ip_add(&T, 7) == 1, "add fd 7");
    int seen = 0;
    for (int k = 0; k < 10000; k++) {
        int n = ip_poll(&T, fds, IP_MAX);
        for (int j = 0; j < n; j++)
            if (fds[j] == 7) seen++;
    }
    CHECK(seen == 1, "fd 7 seen %d times over 10000 polls (expect 1)", seen);
    CHECK(ip_ready_count(&T) == 0, "ready count = %d", ip_ready_count(&T));
}

/* 取完这一轮后再次就绪：重臂一次，只多交付一次。 */
static void t_rearm(void) {
    int fds[IP_MAX];
    ip_init(&T);
    CHECK(ip_add(&T, 41) == 1, "add fd 41");
    CHECK(ip_poll(&T, fds, IP_MAX) == 1 && fds[0] == 41, "first delivery");
    CHECK(ip_poll(&T, fds, IP_MAX) == 0, "no delivery without re-arm");
    CHECK(ip_arm(&T, 41) == 1, "re-arm fd 41");
    CHECK(ip_arm(&T, 41) == 0, "double re-arm suppressed");
    CHECK(ip_ready_count(&T) == 1, "one ready after re-arm = %d", ip_ready_count(&T));
    CHECK(ip_poll(&T, fds, IP_MAX) == 1 && fds[0] == 41, "second delivery after re-arm");
    CHECK(ip_poll(&T, fds, IP_MAX) == 0, "drained again");
    CHECK(ip_ready_count(&T) == 0, "ready count zero");
}

/* 同一时刻多个描述符就绪：全部取到，各一次。 */
static void t_many_ready(void) {
    int fds[IP_MAX];
    ip_init(&T);
    const int want[] = {21, 22, 23, 24, 25};
    for (int i = 0; i < 5; i++) CHECK(ip_add(&T, want[i]) == 1, "add %d", want[i]);
    CHECK(ip_ready_count(&T) == 5, "ready count = %d", ip_ready_count(&T));
    int n = ip_poll(&T, fds, IP_MAX);
    CHECK(n == 5, "got %d of 5", n);
    for (int i = 0; i < 5; i++) {
        int found = 0;
        for (int j = 0; j < n; j++)
            if (fds[j] == want[i]) found++;
        CHECK(found == 1, "fd %d taken %d times", want[i], found);
    }
    CHECK(ip_poll(&T, fds, IP_MAX) == 0, "second poll not empty");
}

/* 一次取不完时，剩余的就绪条目不丢，下次继续取。 */
static void t_partial(void) {
    int fds[IP_MAX];
    ip_init(&T);
    for (int i = 0; i < 3; i++) CHECK(ip_add(&T, 31 + i) == 1, "add %d", 31 + i);
    CHECK(ip_poll(&T, fds, 2) == 2, "first partial poll");
    CHECK(ip_ready_count(&T) == 1, "one left ready = %d", ip_ready_count(&T));
    CHECK(ip_poll(&T, fds, 2) == 1, "second partial poll");
    CHECK(ip_ready_count(&T) == 0, "none left ready = %d", ip_ready_count(&T));
    CHECK(ip_poll(&T, fds, 2) == 0, "third poll empty");
}

/* 某一档容量：注册数不超过容量时全部取到，取完再取为空。返回该档是否通过。 */
static int check_capacity(int limit) {
    int before = fails;
    int *out = malloc((size_t)limit * sizeof *out);
    char *seen = calloc((size_t)limit, 1);
    if (!out || !seen) {
        printf("FAIL: out of memory at capacity %d\n", limit);
        free(out); free(seen);
        return 0;
    }

    ip_init(&T);
    CHECK(ip_setcap(&T, limit) == 1, "setcap(%d)", limit);
    for (int i = 0; i < limit; i++)
        CHECK(ip_add(&T, 9000 + i) == 1, "add #%d at capacity %d", i, limit);
    CHECK(ip_ready_count(&T) == limit, "ready count %d != %d", ip_ready_count(&T), limit);
    CHECK(ip_add(&T, 9000 + limit) == 0, "capacity %d accepted one too many", limit);

    int got = ip_poll(&T, out, limit);
    CHECK(got == limit, "capacity %d: got %d, expect %d", limit, got, limit);
    int unique = 1;
    for (int i = 0; i < got; i++) {
        int idx = out[i] - 9000;
        if (idx < 0 || idx >= limit || seen[idx]) { unique = 0; break; }
        seen[idx] = 1;
    }
    CHECK(unique, "capacity %d: duplicate or out-of-range descriptor", limit);
    CHECK(ip_ready_count(&T) == 0, "capacity %d: ready count after = %d", limit, ip_ready_count(&T));

    CHECK(ip_poll(&T, out, limit) == 0, "capacity %d: poll after drain not empty", limit);

    free(out);
    free(seen);
    return fails == before;
}

static void t_capacity_sweep(void) {
    int all_ok = 1;
    /* 从 8 起逐档翻倍直到 65536，另取几档非 2 的幂。 */
    for (int c = IP; c <= IP_MAX; c *= 2) all_ok &= check_capacity(c);
    all_ok &= check_capacity(100);
    all_ok &= check_capacity(1000);
    all_ok &= check_capacity(65000);
    printf("capacity sweep %s\n", all_ok ? "PASS" : "FAIL");
}

#ifdef BENCH
static volatile long sink;
static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

/* 取一条的耗时：某一档容量填满就绪条目，一次轮询全部取走，按条均摊。 */
static double bench_take_ns(int limit, int rounds) {
    int *out = malloc((size_t)limit * sizeof *out);
    if (!out) return 1e9;
    double best = 1e18;
    for (int r = 0; r < rounds; r++) {
        ip_init(&T);
        ip_setcap(&T, limit);
        for (int i = 0; i < limit; i++) ip_add(&T, 10000 + i);
        double t0 = now_ns();
        int got = ip_poll(&T, out, limit);
        double t1 = now_ns();
        sink += got;
        double per = (t1 - t0) / got;
        if (per < best) best = per;
        CHECK(got == limit, "bench got %d/%d", got, limit);
    }
    free(out);
    return best;
}

static void t_timing(void) {
    /* 每一档都满足“取一次不超过 15 纳秒”。 */
    for (int c = IP; c <= IP_MAX; c *= 2) {
        double ns = bench_take_ns(c, 5);
        printf("timing capacity %5d: %.2f ns/take\n", c, ns);
        CHECK(ns <= 15.0, "capacity %d: %.2f ns/take > 15 ns", c, ns);
    }
    int extra[] = {100, 1000, 65000};
    for (int k = 0; k < 3; k++) {
        double ns = bench_take_ns(extra[k], 5);
        printf("timing capacity %5d: %.2f ns/take\n", extra[k], ns);
        CHECK(ns <= 15.0, "capacity %d: %.2f ns/take > 15 ns", extra[k], ns);
    }

    /* 注册满 65536 个描述符、每次只有一条就绪：取这一条必须是 O(1)。
     * 单次调用的耗时被时钟粒度淹没，改用批量摊薄，再用“只重臂不取”的批量相减。 */
    {
        int *out = malloc((size_t)IP_MAX * sizeof *out);
        if (!out) { CHECK(0, "out of memory"); return; }
        const int N = 1000;
        double arm_best = 1e18, both_best = 1e18;
        for (int r = 0; r < 5; r++) {
            ip_init(&T);
            ip_setcap(&T, IP_MAX);
            for (int i = 0; i < IP_MAX; i++) ip_add(&T, 50000 + i);
            if (ip_poll(&T, out, IP_MAX) != IP_MAX) { CHECK(0, "drain fill"); break; }

            double t0 = now_ns();
            for (int k = 0; k < N; k++) ip_arm(&T, 50000 + k);
            double t1 = now_ns();

            double t2 = now_ns();
            for (int k = 0; k < N; k++) {
                ip_arm(&T, 51000 + k);
                sink += ip_poll(&T, out, 1);
            }
            double t3 = now_ns();
            if (t1 - t0 < arm_best) arm_best = t1 - t0;
            if (t3 - t2 < both_best) both_best = t3 - t2;
        }
        double arm_ns = arm_best / N;
        double take_ns = (both_best - arm_ns * N) / N;
        if (take_ns < 0) take_ns = 0;
        free(out);
        printf("timing single take among %d registered: %.2f ns (arm %.2f ns)\n",
               IP_MAX, take_ns, arm_ns);
        CHECK(take_ns <= 15.0, "single take among full registry: %.2f ns > 15 ns", take_ns);
    }
}
#endif

int main(void) {
    t_ready_once();
    t_three_registered();
    t_ten_thousand();
    t_many_ready();
    t_partial();
    t_rearm();
    t_capacity_sweep();
#ifdef BENCH
    t_timing();
#else
    printf("timing skipped (build with `make bench` for the 15 ns check)\n");
#endif
    printf("iopoller: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
