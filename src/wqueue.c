#include "wqueue.h"
void wq_init(wqt_t *t) { t->n = 0; }
int wq_add(wqt_t *t, unsigned long sec, int len) {
    if (t->n >= WQ) return 0;
    t->e[t->n].sec = sec; t->e[t->n].len = len; t->e[t->n].used = 1; t->n++;
    return 1;
}
int wq_merge(wqt_t *t) {
    int merged = 0;
    /* 判相邻用 sec 相等，同一个扇区的两次写被当成相邻合并，后面的丢了 */
    for (int i = 0; i < t->n; i++)
        for (int j = i + 1; j < t->n; j++)
            if (t->e[i].sec == t->e[j].sec) { t->e[j].used = 0; merged++; }
    return merged;
}
