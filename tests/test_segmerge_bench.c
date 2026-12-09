/*
 * segmerge 闸门 5 微基准：合并一次 <= 30ns。
 *
 * 方法论（对抗共享机器上的计时噪声）：
 *   - 21 轮独立测量，每轮 2,000,000 次，取中位数；
 *   - clock_gettime(CLOCK_MONOTONIC) 只包住计时循环；
 *   - 累计结果汇入 volatile sink，防止编译器把合并算没；
 *   - 分别量三个口径：内联原语 sg_merge_pair、表合并热路径 sg_merge
 *     （每轮把两条段恢复成待合并状态）、完整写表路径 sg_init+sg_add*2+sg_merge；
 *   - 30ns 严格门限只在 -O1/-O2 且无 sanitizer 的构建下判定
 *     （__OPTIMIZE__ 且无 __SANITIZE_*__）；-O0 或 ASan/UBSan/TSan 下
 *     计时不代表上线性能，只打印数值并以 0 退出，由 verify_segmerge.sh
 *     用 -O2 构建执行严格闸门。
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include "segmerge.h"

enum { ROUNDS = 21, ITERS = 2000000 };

static double now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1.0e9 + (double)ts.tv_nsec;
}

static int dbl_cmp(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median_ns(double *v)
{
    qsort(v, ROUNDS, sizeof(v[0]), dbl_cmp);
    return v[ROUNDS / 2];
}

int main(void)
{
    double p_prim[ROUNDS], p_merge[ROUNDS], p_full[ROUNDS];
    volatile long sink = 0;
    long os, ol;

    /* 计时对象的正确性 sanity */
    if (!sg_merge_pair(0, 100, 100, 100, &os, &ol) || os != 0 || ol != 200) {
        printf("bench sanity FAIL: adjacent pair -> [%ld,%ld)\n", os, ol);
        return 1;
    }
    if (sg_merge_pair(0, 100, 101, 100, &os, &ol)) {
        printf("bench sanity FAIL: gapped pair must not merge\n");
        return 1;
    }

    for (int r = 0; r < ROUNDS; r++) {
        long acc = 0;
        double t0, t1;

        /* 口径 1：内联两段合并原语。参数由运行时哈希产生，
         * 相邻关系不变（第二段起点 = 第一段终点），防止常量折叠。 */
        uint64_t h = 0x123456789abcdef0ULL ^ (uint64_t)r;
        t0 = now_ns();
        for (long i = 0; i < ITERS; i++) {
            h ^= h << 13; h ^= h >> 7; h ^= h << 17;
            long sh = (long)(h & 0xffff);
            long a, b;
            if (sg_merge_pair(sh, 100, 100 + sh, 100, &a, &b))
                acc += a + b;
        }
        t1 = now_ns();
        p_prim[r] = (t1 - t0) / (double)ITERS;
        sink += acc;

        /* 口径 2：sg_merge 两条段热路径。循环内恢复行状态后调用，
         * 恢复的是 6 个整数写，属于“准备一次合并”的最小固定开销。 */
        static sgt_t t;
        sg_init(&t);
        sg_add(&t, 0, 100);
        sg_add(&t, 100, 100);
        acc = 0;
        t0 = now_ns();
        for (long i = 0; i < ITERS; i++) {
            t.e[0].start = 0;
            t.e[0].len = 100;
            t.e[0].used = 1;
            t.e[1].start = 100;
            t.e[1].len = 100;
            t.e[1].used = 1;
            t.n = 2;
            sg_merge(&t);
            acc += t.e[0].len;
        }
        t1 = now_ns();
        p_merge[r] = (t1 - t0) / (double)ITERS;
        sink += acc;

        /* 口径 3：完整写表路径：每次 init + 两条 add + merge。 */
        acc = 0;
        t0 = now_ns();
        for (long i = 0; i < ITERS; i++) {
            static sgt_t u;
            sg_init(&u);
            sg_add(&u, 0, 100);
            sg_add(&u, 100, 100);
            sg_merge(&u);
            acc += u.e[0].len;
        }
        t1 = now_ns();
        p_full[r] = (t1 - t0) / (double)ITERS;
        sink += acc;
    }

    {
        double m_prim = median_ns(p_prim);
        double m_merge = median_ns(p_merge);
        double m_full = median_ns(p_full);
        printf("segmerge bench: median of %d rounds x %ld iterations (sink=%ld)\n",
               ROUNDS, (long)ITERS, (long)sink);
        printf("  pair inline primitive : %7.2f ns/call\n", m_prim);
        printf("  sg_merge two-seg path : %7.2f ns/merge  (gate 5 metric)\n",
               m_merge);
        printf("  init+2add+sg_merge    : %7.2f ns/merge  (full write path)\n",
               m_full);
    }

    /* 规模路径计时：有序相邻链（跳过排序）与乱序链（走堆排序），n=10000。 */
    {
        static sgt_t st;
        static int perm[10000];
        double t0, t1;
        int m, k;

        sg_init(&st);
        for (int i = 0; i < 10000; i++)
            sg_add(&st, (long)i * 100, 100);
        t0 = now_ns();
        m = sg_merge(&st);
        t1 = now_ns();
        k = sg_count(&st);
        printf("  scale ordered chain n=10000: merged_away=%d segments=%d "
               "time=%.3f ms\n", m, k, (t1 - t0) / 1.0e6);

        for (int i = 0; i < 10000; i++)
            perm[i] = i;
        uint64_t state = 0xabcdef123456789ULL;
        for (int i = 9999; i > 0; i--) {
            state ^= state << 13; state ^= state >> 7; state ^= state << 17;
            int j = (int)(state % (uint64_t)(i + 1));
            int tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
        }
        sg_init(&st);
        for (int i = 0; i < 10000; i++)
            sg_add(&st, (long)perm[i] * 100, 100);
        t0 = now_ns();
        m = sg_merge(&st);
        t1 = now_ns();
        k = sg_count(&st);
        printf("  scale shuffled chain n=10000: merged_away=%d segments=%d "
               "time=%.3f ms (%.1f ns/segment)\n",
               m, k, (t1 - t0) / 1.0e6, (t1 - t0) / 10000.0);
    }

    /* 闸门 5 判定 */
    int strict = 1;
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || \
    defined(__SANITIZE_UNDEFINED__)
    strict = 0;
    printf("gate 5: SKIP strict 30ns threshold (sanitizer build, timing not representative)\n");
#elif !defined(__OPTIMIZE__)
    strict = 0;
    printf("gate 5: SKIP strict 30ns threshold (-O0 debug build; "
           "scripts/verify_segmerge.sh enforces it at -O2)\n");
#endif

    if (strict) {
        /* 重新取一次门限口径的中位数（上面已排序过数组，median_ns 幂等）。 */
        double m_merge = median_ns(p_merge);
        if (m_merge <= 30.0) {
            printf("GATE 5: PASS — one sg_merge on two adjacent segments "
                   "median %.2f ns <= 30 ns\n", m_merge);
            return 0;
        }
        printf("GATE 5: FAIL — median %.2f ns > 30 ns\n", m_merge);
        return 1;
    }
    printf("GATE 5: informational only in this build\n");
    return 0;
}
