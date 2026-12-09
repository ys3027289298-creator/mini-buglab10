#include "prereserve.h"
void pr_init(pr_t *r) { r->reserved = 0; r->committed = 0; }
int pr_reserve(pr_t *r, int n, int avail) {
    if (n < 0 || n > avail) return 0;
    r->reserved += n;
    return 1;
}
int pr_commit(pr_t *r, int n) {
    if (n < 0 || n > r->reserved) return 0;
    r->reserved -= n;
    r->committed += n;
    return 1;
}
int pr_rollback(pr_t *r) { r->reserved = 0; return 1; }
