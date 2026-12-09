#include <stdlib.h>
#include "swapin.h"

void sw_init(sw_t *s) { s->slot = -1; s->inmem = 1; }

int swtab_init(swtab_t *t, int nslots) {
    if (nslots <= 0) return 0;
    t->nslots = nslots;
    t->used = 0;
    t->occ = calloc((size_t)nslots, 1);
    return t->occ != NULL;
}

void swtab_destroy(swtab_t *t) {
    free(t->occ);
    t->occ = NULL;
    t->nslots = 0;
    t->used = 0;
}

int sw_out(swtab_t *t, sw_t *s, int slot) {
    if (s->slot >= 0) return 0;              /* 页已占着一个槽，不能再占第二个 */
    if (slot < 0 || slot >= t->nslots) return 0;
    if (t->occ[slot]) return 0;              /* 槽已被别的页占着 */
    t->occ[slot] = 1;
    t->used++;
    s->slot = slot;
    s->inmem = 0;
    return 1;
}

int sw_in(swtab_t *t, sw_t *s) {
    if (s->slot < 0) return 0;               /* 页不在交换区 */
    t->occ[s->slot] = 0;                     /* 换入之后槽要清掉 */
    t->used--;
    s->slot = -1;
    s->inmem = 1;
    return 1;
}

int swtab_used(const swtab_t *t) { return t->used; }
