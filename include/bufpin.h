#include <stddef.h>
/* 缓冲钉住：钉住的缓冲不能被换出。
 * 表大小在 bp_init 时指定（8 到一百万均可）。
 * 不变式：未钉住且在读/在用的缓冲挂在可换出链表上，
 * 换出只从链表头取，钉住的缓冲永远不在链表上。 */
typedef struct { int pinned; int dirty; int used; long prev, next; } bpent_t;
typedef struct { bpent_t *e; size_t n; long head; } bpt_t;
int  bp_init(bpt_t *t, size_t n);   /* 失败返回 0 */
void bp_destroy(bpt_t *t);
int  bp_pin(bpt_t *t, size_t i);
int  bp_unpin(bpt_t *t, size_t i);
long bp_evict(bpt_t *t);            /* 无可换出缓冲返回 -1 */
