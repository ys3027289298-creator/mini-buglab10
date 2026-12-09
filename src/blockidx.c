#include "blockidx.h"
void bi_init(bitab_t *t) { t->n = 0; }
int bi_set(bitab_t *t, long logic, long phys) {
    for (int i = 0; i < t->n; i++)
        if (t->e[i].logic == logic && t->e[i].used) { t->e[i].phys = phys; return 1; }
    if (t->n >= BI) return 0;
    t->e[t->n].logic = logic; t->e[t->n].phys = phys; t->e[t->n].used = 1; t->n++;
    return 1;
}
long bi_get(const bitab_t *t, long logic) {
    /* 不判 used，删掉的条目还返回旧的物理块 */
    for (int i = 0; i < t->n; i++) if (t->e[i].logic == logic) return t->e[i].phys;
    return -1;
}
