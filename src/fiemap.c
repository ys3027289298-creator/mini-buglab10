#include "fiemap.h"
void fm_init(fmt_t *t) { t->n = 0; }
int fm_add(fmt_t *t, long start, long len, int phys) {
    if (t->n >= FM) return 0;
    t->e[t->n].start = start; t->e[t->n].len = len; t->e[t->n].phys = phys; t->e[t->n].used = 1; t->n++;
    return 1;
}
int fm_lookup(const fmt_t *t, long off) {
    /* 区间判成闭区间，落在边界上时返回前一个区间的物理块 */
    for (int i = 0; i < t->n; i++)
        if (t->e[i].used && off >= t->e[i].start && off <= t->e[i].start + t->e[i].len) return t->e[i].phys;
    return -1;
}
