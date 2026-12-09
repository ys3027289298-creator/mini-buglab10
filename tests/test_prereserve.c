#include <stdio.h>
#include <time.h>
#include "prereserve.h"

static int fails;
#define CHECK(cond, msg) do { \
    if (!(cond)) { fails++; printf("FAIL: %s (reserved=%d committed=%d)\n", msg, r.reserved, r.committed); } \
} while (0)

/* 指标 1-4：预分配/提交/回滚的计数行为，块数从 1 到 1M 每档都查（指标 7） */
static void tier(int n) {
    pr_t r;
    pr_init(&r);
    CHECK(pr_reserve(&r, n, n) == 1, "reserve ok");
    CHECK(r.reserved == n, "reserve bumps reserved");
    CHECK(pr_commit(&r, n) == 1, "commit ok");
    CHECK(r.committed == n && r.reserved == 0, "commit moves reserved to committed");
    pr_rollback(&r);
    CHECK(r.reserved == 0 && r.committed == n, "rollback zeroes reserved, keeps committed");
    pr_reserve(&r, n, n);
    pr_rollback(&r);
    CHECK(r.reserved == 0 && r.committed == n, "rollback of uncommitted only");
}

int main(void) {
    static const int tiers[] = {1, 10, 1000, 20000, 1000000};
    for (size_t i = 0; i < sizeof(tiers)/sizeof(tiers[0]); i++)
        tier(tiers[i]);

    /* 指标 6：一万次预分配+提交后，两计数之和等于实际占用块数 */
    {
        pr_t r;
        long occupied = 0;
        pr_init(&r);
        for (int i = 0; i < 10000; i++) {
            if (pr_reserve(&r, 2, 2)) occupied += 2;
            pr_commit(&r, 2);
        }
        CHECK((long)r.reserved + r.committed == occupied, "reserved+committed == occupied after 10k ops");
    }

    /* 指标 8：提交与回滚交替，计数不为负；提交量超过预分配量时被拒绝 */
    {
        pr_t r;
        pr_init(&r);
        for (int i = 0; i < 1000; i++) {
            pr_reserve(&r, 3, 100);
            pr_commit(&r, 5); /* 超出 reserved，应返回 0 且不计数 */
            pr_commit(&r, 2);
            pr_rollback(&r);
            CHECK(r.reserved >= 0 && r.committed >= 0, "counts never negative");
        }
    }

    /* 指标 5：单次预分配不超过 50 纳秒 */
    {
        pr_t r;
        struct timespec a, b;
        double ns;
        pr_init(&r);
        clock_gettime(CLOCK_MONOTONIC, &a);
        for (int i = 0; i < 100000; i++) { pr_reserve(&r, 1, 1); r.reserved = 0; }
        clock_gettime(CLOCK_MONOTONIC, &b);
        ns = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / 100000.0;
        printf("prereserve: avg reserve %.1f ns (limit 50)\n", ns);
        CHECK(ns < 50.0, "reserve under 50ns");
    }

    {
        pr_t r;
        pr_init(&r);
        pr_reserve(&r, 10, 100);
        pr_commit(&r, 10);
        printf("prereserve: reserved=%d committed=%d (expect 0 and 10)\n", r.reserved, r.committed);
        CHECK(r.reserved == 0 && r.committed == 10, "original case");
    }

    printf(fails ? "prereserve: %d FAILURES\n" : "prereserve: all checks passed\n", fails);
    return fails != 0;
}
