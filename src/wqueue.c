#include "wqueue.h"

void wq_init(wqt_t *t) {
    if (t == NULL) return;
    t->n = 0;
}

void wq_reset(wqt_t *t) {
    if (t == NULL) return;
    t->n = 0;
}

int wq_add_seq(wqt_t *t, unsigned long sec, int len, unsigned long seq) {
    if (t == NULL || t->n >= WQ) return 0;
    wqent_t *e = &t->e[t->n++];
    e->sec = sec;
    e->len = len;
    e->used = 1;
    e->seq = seq;
    e->parts = 1;
    return 1;
}

int wq_add(wqt_t *t, unsigned long sec, int len) {
    return wq_add_seq(t, sec, len, 0);
}

/* 按 sec 升序的稳定插入排序：sec 相等（同一个扇区的多次写）时保持入队顺序，
 * 这些条目后续也不会被合并。队列容量不超过 4096，小队列上插入排序只有
 * 常数级开销；对已经有序的相邻链是 O(n)。 */
static void wq_sort_by_sec(wqt_t *t) {
    for (int i = 1; i < t->n; i++) {
        wqent_t key = t->e[i];
        int j = i - 1;
        while (j >= 0 && t->e[j].sec > key.sec) {
            t->e[j + 1] = t->e[j];
            j--;
        }
        t->e[j + 1] = key;
    }
}

int wq_merge(wqt_t *t) {
    if (t == NULL || t->n <= 1) return 0;

    wq_sort_by_sec(t);

    int out = 0;
    int merged = 0;
    int i = 0;
    while (i < t->n) {
        wqent_t cur = t->e[i];
        int j = i + 1;

        /* 只合并区间首尾严格相接的写：cur 覆盖 [cur.sec, cur.sec+cur.len)，
         * 下一条从 cur.sec+cur.len 开始才算相邻。
         * 同一个扇区的两次写起点相同，len>0 时 s+len != s，
         * 永远不会走到这个分支，也就不会把后写的那条丢掉。 */
        while (j < t->n && cur.len > 0 &&
               cur.sec + (unsigned long)cur.len == t->e[j].sec) {
            cur.len += t->e[j].len;   /* 长度相加：合并后写的总量不变 */
            cur.parts += t->e[j].parts;
            merged++;
            j++;
        }

        cur.used = 1;
        t->e[out++] = cur;
        i = j;
    }

    t->n = out;
    return merged;
}
