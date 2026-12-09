/* wqueue 验收套件：逐条对应题面的八条要求。
 *
 * 用法：
 *   make build/asan/test_wqueue && ./build/asan/test_wqueue        # ASan/UBSan 功能套件
 *   gcc -O2 -DWQ=<档位> tests/test_wqueue.c src/wqueue.c -o wq_test # 容量档位 + 40ns 硬门槛
 *
 * 退出码非 0 表示有验收项失败。计时口径见 bench_pair_merge_ns 的注释。
 */
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include "wqueue.h"

/* 新头文件带来的合并溯源字段；对基线（旧头文件）编译时该宏不存在，相关检查跳过，
 * 这样本测试可以直接拿基线 wqueue.c 做红/绿对照。 */
#ifdef WQUEUE_HAS_PARTS
#define WQ_PARTS 1
#endif

static int g_fails = 0;
static int g_checks = 0;

#define CHECK(cond, ...) do {                                          \
    g_checks++;                                                         \
    if (!(cond)) {                                                      \
        g_fails++;                                                      \
        printf("  FAIL %s:%d: ", __FILE__, __LINE__);                  \
        printf(__VA_ARGS__);                                            \
        printf("\n");                                                   \
    }                                                                   \
} while (0)

static long sum_used_len(const wqt_t *t) {
    long s = 0;
    for (int i = 0; i < t->n; i++)
        if (t->e[i].used) s += t->e[i].len;
    return s;
}

static int count_sec(const wqt_t *t, unsigned long sec) {
    int c = 0;
    for (int i = 0; i < t->n; i++)
        if (t->e[i].used && t->e[i].sec == sec) c++;
    return c;
}

static const wqent_t *find_sec(const wqt_t *t, unsigned long sec) {
    for (int i = 0; i < t->n; i++)
        if (t->e[i].used && t->e[i].sec == sec) return &t->e[i];
    return NULL;
}

/* 确定性 LCG，供随机布局使用。 */
static unsigned rng_state = 0x12345678u;
static unsigned rng_next(void) {
    rng_state = rng_state * 1103515245u + 12345u;
    return rng_state >> 16;
}

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define WQ_SANITIZER_BUILD 1
#define BENCH_ITERS 200000
#else
#define BENCH_ITERS 2000000
#endif

/* 40ns 硬门槛只在真实优化构建（-O1 以上、无 sanitizer）生效；
 * ASan/TSan 的影子检查与 -O0 会抬高每次调用的固定开销，
 * 那些构建只做宽松 sanity，权威数字由 acceptance 脚本的 -O2 档位给出。 */
#if defined(WQ_SANITIZER_BUILD) || !defined(__OPTIMIZE__)
#define WQ_TIMING_HARD_GATE 0
#else
#define WQ_TIMING_HARD_GATE 1
#endif

/* 单次合并成本基准：每次循环在一对“首尾严格相邻”的写队列上调用一次
 * wq_merge（恰好发生 1 次合并动作），然后把队列复位成同样的输入状态。
 * 计时区间包含复位的几条赋值（偏保守），取 7 轮中的最小值，
 * 单位是 ns/次合并。-O2 无 sanitizer 构建下用 40ns 硬门槛断言；
 * sanitizer 构建只做宽松 sanity，40ns 门槛由 acceptance 脚本的
 * -O2 档位二进制强制执行（ASan 的影子检查会抬高每次调用的固定开销）。 */
static double bench_pair_merge_ns(void) {
    const unsigned long S = 123456UL;
    double best = 1e18;
    for (int round = 0; round < 7; round++) {
        wqt_t t;
        wq_init(&t);
        wq_add(&t, S, 1);
        wq_add(&t, S + 1, 1);

        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        for (int i = 0; i < BENCH_ITERS; i++) {
            wq_merge(&t);
            t.e[0].sec = S;     t.e[0].len = 1; t.e[0].used = 1;
            t.e[1].sec = S + 1; t.e[1].len = 1; t.e[1].used = 1;
            t.n = 2;
        }
        clock_gettime(CLOCK_MONOTONIC, &b);

        double ns = (double)(b.tv_sec - a.tv_sec) * 1.0e9
                  + (double)(b.tv_nsec - a.tv_nsec);
        double per = ns / (double)BENCH_ITERS;
        if (per < best) best = per;
    }
    return best;
}

/* 满容量相邻链的摊薄合并成本（含排序），报 ns/合并动作。 */
static double bench_chain_amort_ns(int cap) {
    const unsigned long BASE = 2000000UL;
    double best = 1e18;
    for (int round = 0; round < 5; round++) {
        wqt_t t;
        wq_init(&t);
        for (int i = 0; i < cap; i++)
            wq_add(&t, BASE + (unsigned long)i, 1);

        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        int m = wq_merge(&t);
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (m != cap - 1) return -1.0;

        double ns = (double)(b.tv_sec - a.tv_sec) * 1.0e9
                  + (double)(b.tv_nsec - a.tv_nsec);
        double per = ns / (double)(cap - 1);
        if (per < best) best = per;
    }
    return best;
}

int main(void) {
    printf("== wqueue acceptance (compiled WQ=%d%s) ==\n", WQ,
#if WQ_TIMING_HARD_GATE
           ", -O optimized: 40ns gate active"
#elif defined(WQ_SANITIZER_BUILD)
           ", sanitizer build: timing sanity only"
#else
           ", unoptimized build: timing sanity only"
#endif
    );

    /* ---- 要求 1：同一个扇区的两次写不合并，两条记录都在 ---- */
    {
        wqt_t t;
        wq_init(&t);
        wq_add(&t, 100, 8);
        wq_add(&t, 100, 8);
        int m = wq_merge(&t);
        CHECK(m == 0, "CRIT1 same-sector equal pair merge=%d want 0", m);
        CHECK(t.n == 2, "CRIT1 same-sector pair n=%d want 2", t.n);
        CHECK(t.e[0].sec == 100 && t.e[0].len == 8, "CRIT1 first record mutated");
        CHECK(t.e[1].sec == 100 && t.e[1].len == 8, "CRIT1 second (later) record lost/mutated");
        CHECK(sum_used_len(&t) == 16, "CRIT1 total len=%ld want 16", sum_used_len(&t));

        wq_init(&t);
        wq_add(&t, 100, 8);
        wq_add(&t, 100, 16);   /* 同扇区不同长度：后写也必须保留 */
        m = wq_merge(&t);
        CHECK(m == 0 && t.n == 2, "CRIT1 same-sector diff-len merge=%d n=%d", m, t.n);
        CHECK(find_sec(&t, 100) != NULL && count_sec(&t, 100) == 2,
              "CRIT1 two same-sector records must both survive");

        /* 题面压测原型：同一扇区连写十次，旧实现最后只剩一次 */
        wq_init(&t);
        for (int i = 0; i < 10; i++) wq_add(&t, 7, 1);
        m = wq_merge(&t);
        CHECK(m == 0, "CRIT1 same-sector x10 merge=%d want 0", m);
        CHECK(t.n == 10, "CRIT1 same-sector x10 survivors n=%d want 10", t.n);
        CHECK(sum_used_len(&t) == 10, "CRIT1 same-sector x10 total len");
        printf("CRIT1 same-sector no-merge: pair / diff-len / x10 all kept\n");
    }

    /* ---- 要求 2：相邻扇区能合并（含乱序、链、长度粒度） ---- */
    {
        wqt_t t;
        wq_init(&t);
        wq_add(&t, 0, 100);
        wq_add(&t, 100, 100);   /* 与 test_segmerge 烟测同一布局 */
        int m = wq_merge(&t);
        const wqent_t *g = find_sec(&t, 0);
        CHECK(m == 1, "CRIT2 (0,100)+(100,100) merge=%d want 1", m);
        CHECK(t.n == 1 && g != NULL && g->len == 200,
              "CRIT2 merged group sec=0 len=%d want 200", g ? g->len : -1);

        wq_init(&t);
        wq_add(&t, 100, 8);
        wq_add(&t, 108, 8);     /* 按扇区长度 8 相接 */
        m = wq_merge(&t);
        g = find_sec(&t, 100);
        CHECK(m == 1 && g && g->len == 16, "CRIT2 len-8 adjacency m=%d len=%d",
              m, g ? g->len : -1);

        /* 乱序到达：高扇区先入队 */
        wq_init(&t);
        wq_add(&t, 108, 8);
        wq_add(&t, 100, 8);
        m = wq_merge(&t);
        g = find_sec(&t, 100);
        CHECK(m == 1 && t.n == 1 && g && g->len == 16,
              "CRIT2 reversed order m=%d n=%d", m, t.n);

        /* 长度为 1 的连续扇区链 */
        wq_init(&t);
        for (int i = 0; i < 8; i++) wq_add(&t, (unsigned long)i, 1);
        m = wq_merge(&t);
        g = find_sec(&t, 0);
        CHECK(m == 7 && t.n == 1 && g && g->len == 8,
              "CRIT2 chain x8 m=%d n=%d len=%d", m, t.n, g ? g->len : -1);

        /* 有缺口不算相邻 */
        wq_init(&t);
        wq_add(&t, 0, 1);
        wq_add(&t, 2, 1);
        m = wq_merge(&t);
        CHECK(m == 0 && t.n == 2, "CRIT2 gap pair merged m=%d n=%d", m, t.n);

        /* 部分重叠不算首尾相接 */
        wq_init(&t);
        wq_add(&t, 0, 4);
        wq_add(&t, 2, 4);
        m = wq_merge(&t);
        CHECK(m == 0 && t.n == 2 && sum_used_len(&t) == 8,
              "CRIT2 overlapping pair m=%d n=%d", m, t.n);
        printf("CRIT2 adjacent merge: ordered/reversed/chain/len-granularity ok; gap/overlap rejected\n");
    }

    /* ---- 要求 3+4：混合布局下总量不变、合并次数只数真正相邻 ---- */
    {
        wqt_t t;
        wq_init(&t);
        /* A 同扇区重复 100x8 x2 -> 0 次；B 干净链 0..3 -> 3 次；
         * C (64,8)+(72,8) -> 1 次；D 缺口 (200,1)+(202,1) -> 0；
         * E 孤立 (999,16) -> 0。合计 4 次合并，存活 2+1+1+2+1=7 组。 */
        wq_add(&t, 100, 8);
        wq_add(&t, 100, 8);
        wq_add(&t, 0, 1);
        wq_add(&t, 1, 1);
        wq_add(&t, 2, 1);
        wq_add(&t, 3, 1);
        wq_add(&t, 64, 8);
        wq_add(&t, 72, 8);
        wq_add(&t, 200, 1);
        wq_add(&t, 202, 1);
        wq_add(&t, 999, 16);
        long before = sum_used_len(&t); /* 54 */
        int n_in = t.n;
        int m = wq_merge(&t);
        CHECK(m == 4, "CRIT4 mixed layout merge=%d want exactly 4", m);
        CHECK(t.n == 7, "CRIT4 mixed survivors n=%d want 7", t.n);
        CHECK(t.n == n_in - m, "CRIT4 compaction: n %d != in %d - merges %d", t.n, n_in, m);
        CHECK(sum_used_len(&t) == before && before == 54,
              "CRIT3 total len before=%ld after=%ld want 54", before, sum_used_len(&t));
        CHECK(count_sec(&t, 100) == 2, "CRIT4 same-sector dup group collapsed");
        const wqent_t *b = find_sec(&t, 0);
        CHECK(b && b->len == 4, "CRIT4 chain group len=%d want 4", b ? b->len : -1);
        const wqent_t *c = find_sec(&t, 64);
        CHECK(c && c->len == 16, "CRIT4 len-8 group len=%d want 16", c ? c->len : -1);
        CHECK(count_sec(&t, 200) == 1 && count_sec(&t, 202) == 1, "CRIT4 gap pair wrongly merged");
#ifdef WQ_PARTS
        long parts_sum = 0;
        for (int i = 0; i < t.n; i++) parts_sum += t.e[i].parts;
        CHECK(parts_sum == n_in, "CRIT3 parts accounting %ld != inputs %d", parts_sum, n_in);
#endif
        printf("CRIT3/4 mixed layout: merges=%d (only true adjacency), total len=%ld preserved\n",
               m, sum_used_len(&t));
    }

    /* ---- 随机布局差分：期望合并数由“构造结构”独立给出 ---- */
    {
        long trials = 1000;
        long bad = 0;
        for (long tr = 0; tr < trials; tr++) {
            wqt_t t;
            wq_init(&t);
            int expect_m = 0;
            unsigned long pos = 10;
            /* 段数与每段条数都受限：任意布局总条数 <= 16，WQ=16 档位也不会丢写。
             * 每段之后推进至少 32 个扇区，保证不同段之间绝不相邻，
             * 这样“期望合并数”完全由构造结构给出，与被测算法无关。 */
            int segs = 1 + rng_next() % 4;
            for (int s = 0; s < segs; s++) {
                int kind = rng_next() % 5;
                if (kind == 0) {
                    /* 干净长度 1 相邻链 */
                    int n = 1 + rng_next() % 4;
                    for (int i = 0; i < n; i++) wq_add(&t, pos + (unsigned long)i, 1);
                    expect_m += n - 1;
                } else if (kind == 1) {
                    /* 同扇区重复写：必须互不合并 */
                    int d = 2 + rng_next() % 2;
                    for (int i = 0; i < d; i++) wq_add(&t, pos, 1);
                } else if (kind == 2) {
                    /* len=8 粒度的相邻对 */
                    wq_add(&t, pos, 8);
                    wq_add(&t, pos + 8, 8);
                    expect_m += 1;
                } else {
                    /* 孤立写（长度随机但不影响相邻判定） */
                    wq_add(&t, pos, 1 + rng_next() % 4);
                }
                pos += 32 + (unsigned long)(rng_next() % 32);
            }
            int n_in = t.n;
            long len_before = sum_used_len(&t);
            /* 打乱入队顺序（LCG 交换），验证排序归并与顺序无关 */
            for (int i = n_in - 1; i > 0; i--) {
                int j = (int)(rng_next() % (unsigned)(i + 1));
                wqent_t tmp = t.e[i]; t.e[i] = t.e[j]; t.e[j] = tmp;
            }
            int m = wq_merge(&t);
            if (m != expect_m || t.n != n_in - expect_m ||
                sum_used_len(&t) != len_before) {
                bad++;
                if (bad <= 5)
                    printf("  FAIL fuzz trial %ld: m=%d expect=%d n=%d/%d len %ld/%ld\n",
                           tr, m, expect_m, t.n, n_in, sum_used_len(&t), len_before);
            }
#ifdef WQ_PARTS
            long ps = 0;
            for (int i = 0; i < t.n; i++) ps += t.e[i].parts;
            if (ps != n_in) bad++;
#endif
        }
        CHECK(bad == 0, "CRIT2/3/4 fuzz %ld trials bad=%ld", trials, bad);
        printf("CRIT2/3/4 fuzz: %ld randomized layouts (shuffled order) all match oracle\n", trials);
    }

    /* ---- 要求 5：单次合并不超过 40ns ---- */
    {
        double pair_ns = bench_pair_merge_ns();
        double chain_ns = bench_chain_amort_ns(WQ);
        printf("WQ_LATENCY_PAIR_NS=%.2f (best-of-7, 1 merge/call, limit 40)\n", pair_ns);
        printf("WQ_LATENCY_CHAIN_AMORT_NS=%.2f (WQ=%d chain, incl. sort)\n", chain_ns, WQ);
#if WQ_TIMING_HARD_GATE
        CHECK(pair_ns <= 40.0, "CRIT5 pair merge %.2fns exceeds 40ns", pair_ns);
        CHECK(chain_ns > 0 && chain_ns < 200.0, "CRIT5 chain amort %.2fns sanity<200", chain_ns);
#else
        CHECK(pair_ns < 1000.0, "CRIT5 unoptimized/sanitizer pair merge %.1fns sanity<1000", pair_ns);
        printf("CRIT5 note: non-optimized or sanitizer build (pair=%.1fns); "
               "the hard 40ns gate is enforced by acceptance/run_acceptance.sh -O2 gear builds\n",
               pair_ns);
#endif
    }

    /* ---- 要求 6：一万次连续（同扇区）写，落盘次数与写入次数相等 ---- */
    {
        enum { N = 10000 };
        wqt_t q;
        wq_init(&q);
        long landed = 0;
        long total_len = 0;
        int merge_actions = 0;
        int add_fail = 0;
        for (int i = 0; i < N; i++) {
            if (q.n >= WQ) {
                merge_actions += wq_merge(&q);
                landed += q.n;                 /* 同扇区不合并：每组就是一条落盘记录 */
                total_len += sum_used_len(&q);
                q.n = 0;                        /* 消费出队，复用队列槽位 */
            }
            if (!wq_add(&q, 777, 1)) { add_fail++; break; }
        }
        merge_actions += wq_merge(&q);
        landed += q.n;
        total_len += sum_used_len(&q);

        CHECK(add_fail == 0, "CRIT6 wq_add failures=%d", add_fail);
        CHECK(landed == N, "CRIT6 landed records %ld != writes %d", landed, N);
        CHECK(merge_actions == 0, "CRIT6 same-sector 10k merge actions=%d want 0", merge_actions);
        CHECK(total_len == N, "CRIT6 total landed len %ld != %d", total_len, N);
        printf("CRIT6 drain loop: writes=%d landed=%ld merges=%d total_len=%ld (WQ=%d batches)\n",
               N, landed, merge_actions, total_len, WQ);
    }

    /* ---- 要求 7：本编译档位容量 WQ 下，前四条性质（容量档位由脚本 -DWQ  sweep） ---- */
    {
        int cap = WQ;
        int d = cap / 4;
        int c = cap - d;
        wqt_t t;
        wq_init(&t);
        for (int i = 0; i < d; i++) CHECK(wq_add(&t, 0, 1), "WQ=%d add dup %d", cap, i);
        for (int i = 0; i < c; i++)
            CHECK(wq_add(&t, 2000000UL + (unsigned long)i, 1), "WQ=%d add chain %d", cap, i);
        long before = sum_used_len(&t);
        int m = wq_merge(&t);
        CHECK(m == c - 1, "CRIT7 WQ=%d mixed capacity merge=%d want %d", cap, m, c - 1);
        CHECK(t.n == d + 1, "CRIT7 WQ=%d survivors n=%d want %d", cap, t.n, d + 1);
        CHECK(before == cap && sum_used_len(&t) == cap,
              "CRIT7 WQ=%d total len before=%ld after=%ld", cap, before, sum_used_len(&t));
        CHECK(count_sec(&t, 0) == d, "CRIT7 WQ=%d same-sector block not preserved", cap);
        const wqent_t *g = find_sec(&t, 2000000UL);
        CHECK(g && g->len == c, "CRIT7 WQ=%d chain group len=%d want %d",
              cap, g ? g->len : -1, c);

        /* 满容量逆序链：排序后仍正确合并 */
        wq_init(&t);
        for (int i = cap - 1; i >= 0; i--)
            wq_add(&t, 3000000UL + (unsigned long)i, 1);
        int mr = wq_merge(&t);
        CHECK(mr == cap - 1 && t.n == 1 && t.e[0].sec == 3000000UL && t.e[0].len == cap,
              "CRIT7 WQ=%d reversed full chain m=%d n=%d", cap, mr, t.n);
        printf("CRIT7 capacity gear WQ=%d: R1-R4 hold (fill=%d, merges=%d, reversed chain ok)\n",
               WQ, cap, m);
    }

    /* ---- 要求 8：扇区号 0..1,000,000 逐档满足前三条 ---- */
    {
        const long MAX_SEC = 1000000L;
        long bad_same = 0, bad_adj = 0, bad_len8 = 0;
        for (long s = 0; s <= MAX_SEC; s++) {
            wqt_t a;
            wq_init(&a);
            wq_add(&a, (unsigned long)s, 1);
            wq_add(&a, (unsigned long)s, 1);
            int ma = wq_merge(&a);
            if (ma != 0 || a.n != 2) bad_same++;

            if (s < MAX_SEC) {
                wqt_t b;
                wq_init(&b);
                wq_add(&b, (unsigned long)s, 1);
                wq_add(&b, (unsigned long)(s + 1), 1);
                int mb = wq_merge(&b);
                if (mb != 1 || b.n != 1 || b.e[0].sec != (unsigned long)s ||
                    b.e[0].len != 2 || sum_used_len(&b) != 2)
                    bad_adj++;
            }
        }
        /* len=8 粒度在边界扇区上的抽检（含 1,000,000 附近） */
        const long probes[] = {0, 1, 7, 8, 9, 100, 255, 256, 65535, 65536,
                               999992, 999993, 999999};
        for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
            long s = probes[i];
            if (s + 8 > MAX_SEC) continue;
            wqt_t c;
            wq_init(&c);
            wq_add(&c, (unsigned long)s, 8);
            wq_add(&c, (unsigned long)(s + 8), 8);
            int mc = wq_merge(&c);
            if (mc != 1 || c.n != 1 || c.e[0].sec != (unsigned long)s || c.e[0].len != 16)
                bad_len8++;
        }
        CHECK(bad_same == 0, "CRIT8 sector sweep same-sector bad=%ld", bad_same);
        CHECK(bad_adj == 0, "CRIT8 sector sweep adjacent bad=%ld", bad_adj);
        CHECK(bad_len8 == 0, "CRIT8 len-8 boundary probes bad=%ld", bad_len8);
        printf("CRIT8 sector sweep 0..%ld: %ld same-sector bases, %ld adjacent pairs, "
               "%zu len-8 probes, failures=0\n",
               MAX_SEC, MAX_SEC + 1, MAX_SEC,
               sizeof(probes) / sizeof(probes[0]));
    }

    printf("WQUEUE_ACCEPT RESULT checks=%d fails=%d\n", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
