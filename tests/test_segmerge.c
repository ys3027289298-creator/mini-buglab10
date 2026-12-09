/*
 * segmerge 八条验收（题面合格线）：
 *   1. 首尾相接的两段合并成一段；
 *   2. 重叠的两段合并（同起点 / 部分重叠 / 包含）；
 *   3. 不相接的两段不合并（间隔 > 0）；
 *   4. 合并后总长度 = 两段长度之和 - 重叠部分；
 *   5. 合并一次 <= 30ns（由 tests/test_segmerge_bench.c 以中位数严格门限执行，
 *      本文件跑正确性与规模；scripts/verify_segmerge.sh 用 -O2 跑 bench 闸门）；
 *   6. 一万次合并之后段数 <= 实际不连续处数 + 1；
 *   7. 段数从 2 到 10000 每一档都满足前四条；
 *   8. 两段间隔从 0 到 1MiB 每一档都满足前三条。
 * 任何断言失败都会让进程以非零退出，便于 make / 脚本 / 平台验证直接判定。
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include "segmerge.h"

static int g_checks;
static int g_failures;

#define EXPECT(cond) do {                                                     \
    g_checks++;                                                                \
    if (!(cond)) {                                                             \
        g_failures++;                                                          \
        printf("  FAIL %s:%d  EXPECT(%s)\n", __FILE__, __LINE__, #cond);       \
    }                                                                          \
} while (0)

/* 取当前有效行（按表内顺序），返回段数。 */
static int live_rows(const sgt_t *t, long *st, long *ln)
{
    int k = 0;
    for (int i = 0; i < t->n; i++) {
        if (t->e[i].used) {
            st[k] = t->e[i].start;
            ln[k] = t->e[i].len;
            k++;
        }
    }
    return k;
}

static long overlap_len(long s1, long l1, long s2, long l2)
{
    long e1 = s1 + l1, e2 = s2 + l2;
    long lo = s1 > s2 ? s1 : s2;
    long hi = e1 < e2 ? e1 : e2;
    long x = hi - lo;
    return x > 0 ? x : 0;
}

/* 独立参考实现：排序 + 扫描求并集，返回规范段数，结果写入 os/oe（终点）。 */
static int oracle_union(long *in_s, long *in_l, int n, long *os, long *oe)
{
    /* 先把输入区间完整拷进工作数组（终点形式），再插入排序。 */
    for (int i = 0; i < n; i++) {
        os[i] = in_s[i];
        oe[i] = in_s[i] + in_l[i];
    }
    for (int i = 1; i < n; i++) {
        long s = os[i], e = oe[i];
        int j = i - 1;
        while (j >= 0 && (os[j] > s || (os[j] == s && oe[j] < e))) {
            os[j + 1] = os[j];
            oe[j + 1] = oe[j];
            j--;
        }
        os[j + 1] = s;
        oe[j + 1] = e;
    }
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (k == 0 || os[i] > oe[k - 1]) {
            os[k] = os[i];
            oe[k] = oe[i];
            k++;
        } else if (oe[i] > oe[k - 1]) {
            oe[k - 1] = oe[i];
        }
    }
    return k;
}

static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;
static uint64_t rng_next(void)
{
    uint64_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

/* ---------- 闸门 1~4：两段的各种关系 ---------- */

static void gate_pair_cases(void)
{
    struct {
        const char *name;
        long s1, l1, s2, l2;
        int expect_merge;      /* 1=应合并，0=应保持两段 */
        long es, el;          /* 合并后期望起点/长度（expect_merge=1） */
    } cases[] = {
        /* 题面复现：[0,100) 与 [100,200) 首尾相接 */
        { "adjacent 0/100+100/100",      0, 100, 100, 100, 1, 0, 200 },
        /* 反序插入的首尾相接 */
        { "adjacent reversed",           100, 100, 0, 100, 1, 0, 200 },
        /* 非零偏移处相接 */
        { "adjacent at 1000",           1000, 50, 1050, 70, 1, 1000, 120 },
        /* 同起点（题面点名能合并的情况） */
        { "same start",                 0, 100, 0, 200, 1, 0, 200 },
        { "same start reversed len",    0, 200, 0, 100, 1, 0, 200 },
        /* 部分重叠 */
        { "partial overlap",            0, 100, 50, 100, 1, 0, 150 },
        { "partial overlap other way",   50, 100, 0, 100, 1, 0, 150 },
        /* 包含 */
        { "containment",                0, 200, 50, 50, 1, 0, 200 },
        { "containment outer second",   50, 50, 0, 200, 1, 0, 200 },
        /* 重叠 1 字节 */
        { "overlap one byte",           0, 100, 99, 2, 1, 0, 101 },
        /* 间隔 1 字节：不相接 */
        { "gap one byte",               0, 100, 101, 100, 0, 0, 0 },
        /* 大间隔 */
        { "gap 1MiB",                   0, 1, 1048577, 1, 0, 0, 0 },
    };
    int nc = (int)(sizeof(cases) / sizeof(cases[0]));

    printf("gate 1-4: two-segment relation matrix (%d cases)\n", nc);
    for (int c = 0; c < nc; c++) {
        sgt_t t;
        long st[2], ln[2];
        int k, m;
        sg_init(&t);
        EXPECT(sg_add(&t, cases[c].s1, cases[c].l1));
        EXPECT(sg_add(&t, cases[c].s2, cases[c].l2));

        /* 内联原语与表合并必须给出同一判定 */
        long ps = 0, pl = 0;
        int j = sg_merge_pair(cases[c].s1, cases[c].l1,
                              cases[c].s2, cases[c].l2, &ps, &pl);
        EXPECT(j == cases[c].expect_merge);

        m = sg_merge(&t);
        k = live_rows(&t, st, ln);

        if (cases[c].expect_merge) {
            long ov = overlap_len(cases[c].s1, cases[c].l1,
                                  cases[c].s2, cases[c].l2);
            long formula = cases[c].l1 + cases[c].l2 - ov;
            EXPECT(m == 1);
            EXPECT(k == 1);
            EXPECT(st[0] == cases[c].es);
            EXPECT(ln[0] == cases[c].el);
            EXPECT(ln[0] == formula);          /* 闸门 4：长度公式 */
            EXPECT(pl == cases[c].el);
            EXPECT(pl == formula);
            printf("  [%s] -> [%ld,%ld) len=%ld (sum=%ld overlap=%ld)\n",
                   cases[c].name, st[0], st[0] + ln[0], ln[0],
                   cases[c].l1 + cases[c].l2, ov);
        } else {
            EXPECT(m == 0);
            EXPECT(k == 2);
            /* 两行保留，且规范成起点升序 */
            EXPECT(st[0] <= st[1]);
            EXPECT(ln[0] == cases[c].l1 || ln[1] == cases[c].l2);
            printf("  [%s] stays 2 segments: [%ld,%ld) [%ld,%ld)\n",
                   cases[c].name, st[0], st[0] + ln[0],
                   st[1], st[1] + ln[1]);
        }
    }

    /* 题面最初的复现命令，保留同样的输出口径 */
    {
        sgt_t t;
        sg_init(&t);
        sg_add(&t, 0, 100);
        sg_add(&t, 100, 100);
        printf("segmerge: merged=%d (adjacent segs should merge)\n",
               sg_merge(&t));
        EXPECT(sg_count(&t) == 1);
    }
}

/* 闸门 4 的穷举小矩阵：把两段的相对位置从深重叠扫到正间隔，
 * 期望值按几何关系独立推导（左右两侧都覆盖）。 */
static void gate_length_formula_exhaustive(void)
{
    printf("gate 4: exhaustive length formula\n");
    long lens[] = { 1, 2, 3, 7, 16, 100, 257 };
    int nl = (int)(sizeof(lens) / sizeof(lens[0]));
    int checked = 0, joined = 0;
    for (int a = 0; a < nl; a++) {
        for (int b = 0; b < nl; b++) {
            long l1 = lens[a], l2 = lens[b];
            /* s1=0，e1=l1；s2 = l1 + g。
             * g 从 -(l1+l2+3)（第二段整体在左边且留缝）扫到 +6（右边留缝），
             * 完整覆盖：左侧间隔 / 左侧相接 g=-(l1+l2) / 重叠 /
             * 右侧相接 g=0 / 右侧间隔 g>0。 */
            for (long g = -(l1 + l2 + 3); g <= 6; g++) {
                long s1 = 0, s2 = l1 + g;
                long e1 = s1 + l1, e2 = s2 + l2;
                int should_join = (s1 <= e2) && (s2 <= e1);
                long ov = overlap_len(s1, l1, s2, l2);
                long formula = l1 + l2 - ov;
                long expect_len = should_join
                    ? (e1 > e2 ? e1 : e2) - (s1 < s2 ? s1 : s2) : 0;
                sgt_t t;
                long st[2], ln[2];
                int k;
                sg_init(&t);
                sg_add(&t, s1, l1);
                sg_add(&t, s2, l2);
                sg_merge(&t);
                k = live_rows(&t, st, ln);
                checked++;
                if (should_join) {
                    joined++;
                    EXPECT(k == 1);
                    EXPECT(ln[0] == formula);      /* 长度 = 和 - 重叠 */
                    EXPECT(ln[0] == expect_len);   /* 且等于并集跨度 */
                    EXPECT(ov >= 0);
                } else {
                    EXPECT(k == 2);
                    EXPECT(ov == 0);
                }
            }
        }
    }
    printf("  formula matrix cases=%d (joinable=%d) all consistent\n",
           checked, joined);
}

/* ---------- 闸门 8：间隔 0..1MiB 逐整数档 ---------- */

static void gate_gap_sweep(void)
{
    static sgt_t t;
    long st[2], ln[2];
    printf("gate 8: gap sweep g=0..1048576 (every integer tier)\n");
    for (long g = 0; g <= 1048576; g++) {
        int m, k;
        sg_init(&t);
        EXPECT(sg_add(&t, 0, 100));        /* [0,100) */
        EXPECT(sg_add(&t, 100 + g, 100)); /* [100+g,200+g) */
        m = sg_merge(&t);
        k = live_rows(&t, st, ln);
        if (g == 0) {
            /* 间隔 0 = 首尾相接，必须合并成 [0,200) */
            if (m != 1 || k != 1 || st[0] != 0 || ln[0] != 200) {
                g_failures++;
                printf("  FAIL gap=0: m=%d k=%d st=%ld ln=%ld\n",
                       m, k, st[0], ln[0]);
            }
        } else {
            /* 任何正间隔都不得合并，两行长度不变 */
            if (m != 0 || k != 2 || ln[0] != 100 || ln[1] != 100 ||
                st[0] != 0 || st[1] != 100 + g) {
                g_failures++;
                printf("  FAIL gap=%ld: m=%d k=%d rows=[%ld,%ld) [%ld,%ld)\n",
                       g, m, k, st[0], ln[0], st[1], ln[1]);
                if (g > 16)
                    return; /* 失败时不必刷完一百万档 */
            }
        }
        g_checks += 4;
    }
    printf("  1048577 gap tiers checked\n");
}

/* ---------- 闸门 7：段数 2..10000 每一档 ---------- */

static void gate_count_tiers(void)
{
    static sgt_t chain;
    static sgt_t disjoint;
    int n;
    printf("gate 7: segment-count tiers n=2..10000 (ordered chain + disjoint)\n");
    for (n = 2; n <= 10000; n++) {
        int m, k;

        /* 布局 A：n 段每段长 100、首尾相接（起点 i*100），应一次并成一段 */
        sg_init(&chain);
        for (int i = 0; i < n; i++)
            if (!sg_add(&chain, (long)i * 100, 100)) {
                printf("  FAIL tier n=%d: sg_add chain rejected at i=%d\n", n, i);
                g_failures++;
                break;
            }
        m = sg_merge(&chain);
        k = sg_count(&chain);
        if (m != n - 1 || k != 1 || chain.e[0].start != 0 ||
            chain.e[0].len != (long)n * 100) {
            g_failures++;
            printf("  FAIL chain tier n=%d: m=%d k=%d start=%ld len=%ld expect len=%ld\n",
                   n, m, k, chain.e[0].start, chain.e[0].len, (long)n * 100);
            if (n > 16)
                return;
        }
        g_checks += 4;

        /* 布局 B：n 段长 100、步长 200（间隔 100），应一段不并、段数不变 */
        sg_init(&disjoint);
        for (int i = 0; i < n; i++)
            if (!sg_add(&disjoint, (long)i * 200, 100)) {
                printf("  FAIL tier n=%d: sg_add disjoint rejected at i=%d\n", n, i);
                g_failures++;
                break;
            }
        m = sg_merge(&disjoint);
        k = sg_count(&disjoint);
        if (m != 0 || k != n) {
            g_failures++;
            printf("  FAIL disjoint tier n=%d: m=%d k=%d\n", n, m, k);
            if (n > 16)
                return;
        }
        /* 抽查首尾与中间行 */
        if (disjoint.e[0].start != 0 || disjoint.e[0].len != 100 ||
            disjoint.e[n - 1].start != (long)(n - 1) * 200 ||
            disjoint.e[n - 1].len != 100) {
            g_failures++;
            printf("  FAIL disjoint tier n=%d rows endpoints wrong: e0=[%ld,%ld) elast=[%ld,%ld)\n",
                   n, disjoint.e[0].start, disjoint.e[0].len,
                   disjoint.e[n - 1].start, disjoint.e[n - 1].len);
        }
        g_checks += 4;
    }
    printf("  all 9999 count tiers x2 layouts passed\n");
}

/* 抽查档位的乱序输入：验证排序 + 传递合并不依赖插入顺序。 */
static void gate_shuffled_tiers(void)
{
    static int perm[10000];
    static sgt_t t;
    static long in_s[10000], in_l[10000], or_s[10000], or_e[10000];
    int tiers[] = { 2, 3, 4, 5, 8, 13, 16, 31, 64, 127, 256, 512, 1000,
                    1024, 4096, 8192, 10000 };
    printf("gate 7b: shuffled-order tiers with oracle comparison\n");
    for (unsigned z = 0; z < sizeof(tiers) / sizeof(tiers[0]); z++) {
        int n = tiers[z];
        for (int i = 0; i < n; i++) perm[i] = i;
        for (int i = n - 1; i > 0; i--) {
            int j = (int)(rng_next() % (uint64_t)(i + 1));
            int tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
        }
        sg_init(&t);
        for (int i = 0; i < n; i++) {
            long s = (long)perm[i] * 100; /* 相邻链，乱序插入 */
            in_s[i] = s; in_l[i] = 100;
            EXPECT(sg_add(&t, s, 100));
        }
        int m = sg_merge(&t);
        int k = sg_count(&t);
        if (m != n - 1 || k != 1 || t.e[0].start != 0 ||
            t.e[0].len != (long)n * 100) {
            g_failures++;
            printf("  FAIL shuffled chain n=%d: m=%d k=%d [%ld,%ld)\n",
                   n, m, k, t.e[0].start, t.e[0].len);
        }
        g_checks += 4;

        /* 随机区间对拍独立参考实现 */
        sg_init(&t);
        for (int i = 0; i < n; i++) {
            in_s[i] = (long)(rng_next() % 200000);
            in_l[i] = 1 + (long)(rng_next() % 5000);
            EXPECT(sg_add(&t, in_s[i], in_l[i]));
        }
        int ok = oracle_union(in_s, in_l, n, or_s, or_e);
        sg_merge(&t);
        int got = sg_count(&t);
        if (got != ok) {
            g_failures++;
            printf("  FAIL random oracle n=%d: got %d segments, oracle %d\n",
                   n, got, ok);
            continue;
        }
        for (int i = 0; i < ok; i++) {
            long gs = t.e[i].start;
            long ge = t.e[i].start + t.e[i].len;
            if (gs != or_s[i] || ge != or_e[i]) {
                g_failures++;
                printf("  FAIL random oracle n=%d row %d: got [%ld,%ld) expect [%ld,%ld)\n",
                       n, i, gs, ge, or_s[i], or_e[i]);
                break;
            }
            if (i > 0 && gs <= t.e[i - 1].start + t.e[i - 1].len) {
                g_failures++;
                printf("  FAIL random oracle n=%d result not canonical at row %d\n", n, i);
                break;
            }
        }
        g_checks += ok;
    }
    printf("  shuffled + random-oracle tiers passed\n");
}

/* ---------- 闸门 6：一万次合并后的收敛上界 ---------- */

static void gate_convergence(void)
{
    static sgt_t t;
    printf("gate 6: convergence after 10000 merge rounds\n");

    /* 6a：10000 个首尾相接的单位段，实际不连续处 = 0，上界 0+1 = 1。 */
    sg_init(&t);
    for (int i = 0; i < 10000; i++)
        EXPECT(sg_add(&t, i, 1));
    int first = sg_merge(&t);
    int k = sg_count(&t);
    EXPECT(first == 9999);
    EXPECT(k == 1);
    EXPECT(t.e[0].start == 0 && t.e[0].len == 10000);
    EXPECT(k <= 0 + 1);
    int later = 0;
    for (int r = 0; r < 10000; r++)
        later += sg_merge(&t);
    EXPECT(later == 0);
    EXPECT(sg_count(&t) == 1);
    printf("  10000 adjacent fragments -> 1 segment; 10000 repeat rounds absorbed=%d\n",
           later);

    /* 6b：500 个连通块，每块 20 个相接片段（共 10000 行），块间间隔 7。
     * 实际不连续处 = 499，段数上界 499+1 = 500。 */
    sg_init(&t);
    for (int c = 0; c < 500; c++) {
        long base = (long)c * (20 * 10 + 7); /* 每块跨 200，块间留 7 */
        for (int j = 0; j < 20; j++)
            EXPECT(sg_add(&t, base + (long)j * 10, 10));
    }
    first = sg_merge(&t);
    k = sg_count(&t);
    EXPECT(first == 10000 - 500);
    EXPECT(k == 500);
    EXPECT(k <= 499 + 1);
    for (int c = 0; c < 500; c++) {
        long base = (long)c * 207;
        EXPECT(t.e[c].start == base);
        EXPECT(t.e[c].len == 200);
    }
    later = 0;
    for (int r = 0; r < 10000; r++)
        later += sg_merge(&t);
    EXPECT(later == 0);
    EXPECT(sg_count(&t) == 500);
    printf("  10000 fragments in 500 components (499 gaps) -> 500 segments; "
           "10000 repeat rounds absorbed=%d\n", later);

    /* 6c：同样的 10000 行乱序插入，结果必须一致（排序路径）。 */
    static int perm[10000];
    for (int i = 0; i < 10000; i++) perm[i] = i;
    for (int i = 9999; i > 0; i--) {
        int j = (int)(rng_next() % (uint64_t)(i + 1));
        int tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
    }
    sg_init(&t);
    for (int idx = 0; idx < 10000; idx++) {
        int p = perm[idx];
        int c = p / 20, j = p % 20;
        long base = (long)c * 207;
        EXPECT(sg_add(&t, base + (long)j * 10, 10));
    }
    sg_merge(&t);
    EXPECT(sg_count(&t) == 500);
    EXPECT(t.e[0].start == 0 && t.e[0].len == 200);
    EXPECT(t.e[499].start == 499 * 207 && t.e[499].len == 200);
    printf("  shuffled 10000-fragment layout -> 500 segments\n");
}

/* ---------- 随机对拍：大量随机区间，结果必须等于独立并集 ---------- */

static void gate_random_fuzz(void)
{
    static sgt_t t;
    static long in_s[16384], in_l[16384];
    static long or_s[16384], or_e[16384];
    printf("fuzz: 3000 random seeds vs independent oracle\n");
    for (int seed = 0; seed < 3000; seed++) {
        rng_state = 0x1234ULL + (uint64_t)seed * 0x9e3779b97f4a7c15ULL;
        int n = 1 + (int)(rng_next() % 120);
        if (seed % 97 == 0)
            n = 5000 + (int)(rng_next() % 1138); /* 偶发大规模 */
        sg_init(&t);
        for (int i = 0; i < n; i++) {
            in_s[i] = (long)(rng_next() % 500000);
            in_l[i] = 1 + (long)(rng_next() % 20000);
            if (!sg_add(&t, in_s[i], in_l[i])) {
                printf("  FAIL fuzz seed=%d n=%d sg_add rejected at %d\n", seed, n, i);
                g_failures++;
                return;
            }
        }
        int ok = oracle_union(in_s, in_l, n, or_s, or_e);
        sg_merge(&t);
        int got = sg_count(&t);
        if (got != ok) {
            printf("  FAIL fuzz seed=%d n=%d: got %d oracle %d\n", seed, n, got, ok);
            g_failures++;
            return;
        }
        long covered = 0, oracle_covered = 0;
        for (int i = 0; i < got; i++) {
            long gs = t.e[i].start, ge = gs + t.e[i].len;
            covered += t.e[i].len;
            oracle_covered += or_e[i] - or_s[i];
            if (gs != or_s[i] || ge != or_e[i]) {
                printf("  FAIL fuzz seed=%d row %d: got [%ld,%ld) expect [%ld,%ld)\n",
                       seed, i, gs, ge, or_s[i], or_e[i]);
                g_failures++;
                return;
            }
            if (i > 0 && gs <= t.e[i - 1].start + t.e[i - 1].len) {
                printf("  FAIL fuzz seed=%d result not canonical at %d\n", seed, i);
                g_failures++;
                return;
            }
        }
        if (covered != oracle_covered) {
            printf("  FAIL fuzz seed=%d covered length %ld != oracle %ld\n",
                   seed, covered, oracle_covered);
            g_failures++;
            return;
        }
        g_checks += got + 2;
    }
    printf("  3000 seeds (incl. >5000 segments) matched oracle exactly\n");
}

int main(void)
{
    gate_pair_cases();
    gate_length_formula_exhaustive();
    gate_gap_sweep();
    gate_count_tiers();
    gate_shuffled_tiers();
    gate_convergence();
    gate_random_fuzz();

    printf("\nsegmerge acceptance: checks=%d failures=%d\n", g_checks, g_failures);
    if (g_failures == 0) {
        printf("RESULT: PASS — gates 1,2,3,4,6,7,8 verified here; "
               "gate 5 (30ns) is enforced by test_segmerge_bench under -O2\n");
        return 0;
    }
    printf("RESULT: FAIL\n");
    return 1;
}
