#include "prereserve.h"
void pr_init(pr_t *r) { r->reserved = 0; r->committed = 0; }
int pr_reserve(pr_t *r, int n, int avail) {
    if (n > avail) return 0;
    r->reserved += n;
    return 1;
}
int pr_commit(pr_t *r, int n) {
    /* 提交时只减 reserved，没有把 n 加到 committed */
    r->reserved -= n;
    return 1;
}
int pr_rollback(pr_t *r) { r->reserved = 0; return 1; }
