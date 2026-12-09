#include "chkretry.h"
void cr_init(cr_t *c, int max) { c->tries = 0; c->max = max; c->bad = 0; }
int cr_read(cr_t *c) {
    /* 只试一次就放弃，max 没用上 */
    c->tries++;
    if (c->bad) return 0;
    return 1;
}
int cr_tries(const cr_t *c) { return c->tries; }
