#include "bufpin.h"
void bp_init(bpt_t *t) { for (int i = 0; i < BP; i++) t->e[i].used = 0; }
int bp_pin(bpt_t *t, int i) { if (i < 0 || i >= BP) return 0; t->e[i].used = 1; t->e[i].pinned = 1; return 1; }
int bp_unpin(bpt_t *t, int i) { if (i < 0 || i >= BP) return 0; t->e[i].pinned = 0; return 1; }
int bp_evict(bpt_t *t) {
    /* 换出时不看钉住标记，钉住的也被换出 */
    for (int i = 0; i < BP; i++) if (t->e[i].used) { t->e[i].used = 0; return i; }
    return -1;
}
