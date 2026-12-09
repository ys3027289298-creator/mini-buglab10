#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "swapin.h"

#define NPAGES 64

/* 验收 1-4：换入清槽、换出记槽、一页不占两槽、使用数不超槽数 */
static void check_basic(int nslots) {
    swtab_t t;
    sw_t a, b;
    assert(swtab_init(&t, nslots));
    sw_init(&a);
    sw_init(&b);

    assert(sw_out(&t, &a, 7 % nslots));          /* 换出之后槽被记上 */
    assert(a.slot == 7 % nslots && !a.inmem);
    assert(swtab_used(&t) == 1);

    assert(!sw_out(&t, &a, 8 % nslots));         /* 同一块页不能同时占两个槽 */
    assert(a.slot == 7 % nslots);
    assert(swtab_used(&t) == 1);

    assert(!sw_out(&t, &b, 7 % nslots));         /* 槽被占着，别的页写不进 */
    assert(b.slot == -1 && b.inmem);
    assert(swtab_used(&t) == 1);

    assert(sw_in(&t, &a));                       /* 换入之后槽被清掉 */
    assert(a.slot == -1 && a.inmem);
    assert(swtab_used(&t) == 0);

    assert(sw_out(&t, &b, 7 % nslots));          /* 槽清掉之后可以再用 */
    assert(swtab_used(&t) == 1);
    assert(swtab_used(&t) <= nslots);            /* 使用数不超过槽数 */

    swtab_destroy(&t);
}

/* 验收 8：换入换出交替执行时槽不重复占用 */
static void check_alternating(int nslots) {
    swtab_t t;
    sw_t p[NPAGES];
    assert(swtab_init(&t, nslots));
    for (int i = 0; i < NPAGES; i++) sw_init(&p[i]);

    int model = 0;
    for (int round = 0; round < 200; round++) {
        for (int i = 0; i < NPAGES; i++) {
            int slot = (i * 7 + round * 13) % nslots;
            if (p[i].inmem) {
                if (sw_out(&t, &p[i], slot)) model++;
            } else {
                assert(sw_in(&t, &p[i]));
                model--;
            }
            assert(swtab_used(&t) == model);     /* 使用数与实际相符 */
            assert(swtab_used(&t) <= nslots);
        }
    }
    swtab_destroy(&t);
}

/* 验收 6：一万次换入换出之后槽的使用数与实际相符 */
static void check_10k(void) {
    swtab_t t;
    sw_t p[NPAGES];
    assert(swtab_init(&t, 256));
    for (int i = 0; i < NPAGES; i++) sw_init(&p[i]);

    int model = 0;
    unsigned rng = 12345;
    for (int it = 0; it < 10000; it++) {
        rng = rng * 1103515245u + 12345u;
        int i = (rng >> 16) % NPAGES;
        if (p[i].inmem) {
            int slot = (int)((rng >> 8) % 256);
            if (sw_out(&t, &p[i], slot)) model++;
        } else {
            assert(sw_in(&t, &p[i]));
            model--;
        }
        assert(swtab_used(&t) == model);
    }
    /* 收尾全部换回，槽表必须清零 */
    for (int i = 0; i < NPAGES; i++)
        if (!p[i].inmem) { assert(sw_in(&t, &p[i])); model--; }
    assert(swtab_used(&t) == 0);
    swtab_destroy(&t);
}

/* 验收 5：换入一次不超过二百纳秒 */
static void check_perf(void) {
    swtab_t t;
    sw_t p[NPAGES];
    assert(swtab_init(&t, 4096));
    for (int i = 0; i < NPAGES; i++) sw_init(&p[i]);

    const int iters = 1000000;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int it = 0; it < iters; it++) {
        sw_t *s = &p[it % NPAGES];
        if (s->inmem) sw_out(&t, s, it % 4096);
        else sw_in(&t, s);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9
              + (double)(t1.tv_nsec - t0.tv_nsec);
    double per_swapin = ns / (iters / 2.0);
    printf("swapin: avg swap-in %.1f ns (limit 200 ns)\n", per_swapin);
    assert(per_swapin < 200.0);
    swtab_destroy(&t);
}

int main(void) {
    /* 验收 7：槽数从十六到一百万每一档都满足前四条 */
    int tiers[] = { 16, 64, 256, 1024, 4096, 65536, 1000000 };
    for (size_t i = 0; i < sizeof(tiers) / sizeof(tiers[0]); i++) {
        check_basic(tiers[i]);
        check_alternating(tiers[i]);
    }
    check_10k();
    check_perf();

    /* 原始场景：换出到第七号槽再换回来，槽必须清掉 */
    swtab_t t;
    sw_t s;
    assert(swtab_init(&t, 16));
    sw_init(&s);
    sw_out(&t, &s, 7);
    sw_in(&t, &s);
    printf("swapin: inmem=%d slot=%d used=%d (slot should be cleared)\n",
           s.inmem, s.slot, swtab_used(&t));
    assert(s.slot == -1 && s.inmem && swtab_used(&t) == 0);
    swtab_destroy(&t);

    printf("swapin: all acceptance checks passed\n");
    return 0;
}
