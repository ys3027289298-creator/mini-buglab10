#include <stdlib.h>
#include "bufpin.h"

#define NIL (-1L)

int bp_init(bpt_t *t, size_t n) {
    t->e = calloc(n, sizeof *t->e);
    t->n = t->e ? n : 0;
    t->head = NIL;
    if (n && !t->e) return 0;
    for (size_t i = 0; i < n; i++) t->e[i].prev = t->e[i].next = NIL;
    return 1;
}

void bp_destroy(bpt_t *t) { free(t->e); t->e = NULL; t->n = 0; t->head = NIL; }

static void ll_remove(bpt_t *t, long i) {
    long p = t->e[i].prev, nx = t->e[i].next;
    if (p != NIL) t->e[p].next = nx; else t->head = nx;
    if (nx != NIL) t->e[nx].prev = p;
    t->e[i].prev = t->e[i].next = NIL;
}

static void ll_push(bpt_t *t, long i) {
    t->e[i].prev = NIL;
    t->e[i].next = t->head;
    if (t->head != NIL) t->e[t->head].prev = i;
    t->head = i;
}

int bp_pin(bpt_t *t, size_t i) {
    if (i >= t->n) return 0;
    bpent_t *e = &t->e[i];
    if (e->pinned) return 1;
    if (e->used) ll_remove(t, (long)i);   /* 从可换出链表摘下 */
    e->used = 1;
    e->pinned = 1;
    return 1;
}

int bp_unpin(bpt_t *t, size_t i) {
    if (i >= t->n) return 0;
    bpent_t *e = &t->e[i];
    if (!e->pinned) return 1;
    e->pinned = 0;
    if (e->used) ll_push(t, (long)i);     /* 解除钉住后恢复可换出 */
    return 1;
}

long bp_evict(bpt_t *t) {
    /* 只换出链表头（未钉住且在用），钉住的缓冲不会被换出 */
    long i = t->head;
    if (i == NIL) return -1;
    ll_remove(t, i);
    t->e[i].used = 0;                     /* 换出后标记为不在用，不再被访问 */
    return i;
}
