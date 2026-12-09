#include <sched.h>
#include "writebar.h"

#ifndef WB_SPIN_PAUSE
#define WB_SPIN_PAUSE() sched_yield()
#endif

void wb_init(wb_t *w) {
    atomic_init(&w->seq, 0);
    atomic_init(&w->durable, 0);
    atomic_init(&w->pending, 0);
    atomic_init(&w->last, 0);
}

/* 提交一笔写：分配单调序号，计入待落盘。返回该写的序号。 */
unsigned long wb_write(wb_t *w, unsigned long sec) {
    unsigned long s = atomic_fetch_add_explicit(&w->seq, 1, __ATOMIC_SEQ_CST) + 1;
    atomic_fetch_add_explicit(&w->pending, 1, __ATOMIC_SEQ_CST);
    unsigned long old;
    do {
        old = atomic_load_explicit(&w->last, __ATOMIC_SEQ_CST);
        if (sec <= old) break;
    } while (!atomic_compare_exchange_weak_explicit(
                 &w->last, &old, sec, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
    return s;
}

/*
 * 一笔写确认落盘：推进屏障表水位到该序号，待落盘计数减一。
 * 落盘按提交顺序确认，保证 durable 单调。
 */
unsigned long wb_flush(wb_t *w) {
    unsigned long target =
        atomic_fetch_add_explicit(&w->durable, 1, __ATOMIC_SEQ_CST) + 1;
    atomic_fetch_sub_explicit(&w->pending, 1, __ATOMIC_SEQ_CST);
    return target;
}

/*
 * 屏障：先抓当前提交水位快照 s，然后等到序号 <= s 的写全部落盘。
 * 关键修复——旧实现只清 pending 就返回，第二笔写从未被等待。
 * 这里不修改任何计数，只等 durable 追上快照；屏障期间新提交的写
 * （序号 > s）不阻塞本次屏障，留待下一次屏障。
 */
int wb_barrier(wb_t *w) {
    unsigned long snap = atomic_load_explicit(&w->seq, __ATOMIC_SEQ_CST);
    while (atomic_load_explicit(&w->durable, __ATOMIC_SEQ_CST) < snap)
        WB_SPIN_PAUSE();
    /* 屏障点落库：durable 即屏障表记录的“本卷已刷到”的水位 */
    atomic_thread_fence(__ATOMIC_SEQ_CST);
    return 1;
}

unsigned long wb_last(const wb_t *w) {
    return atomic_load_explicit(&w->last, __ATOMIC_SEQ_CST);
}

unsigned long wb_durable_seq(const wb_t *w) {
    return atomic_load_explicit(&w->durable, __ATOMIC_SEQ_CST);
}

unsigned long wb_pending(const wb_t *w) {
    long p = atomic_load_explicit(&w->pending, __ATOMIC_SEQ_CST);
    return p < 0 ? 0 : (unsigned long)p;
}

int wb_is_durable(const wb_t *w, unsigned long seq) {
    return atomic_load_explicit(&w->durable, __ATOMIC_SEQ_CST) >= seq;
}
