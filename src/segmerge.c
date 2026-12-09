#include "segmerge.h"
void sg_init(sgt_t *t) { t->n = 0; }
int sg_add(sgt_t *t, long start, long len) {
    if (t->n >= SG) return 0;
    t->e[t->n].start = start; t->e[t->n].len = len; t->e[t->n].used = 1; t->n++;
    return 1;
}
int sg_merge(sgt_t *t) {
    /* 只判起点相等，相邻但不重叠的段没合并 */
    int m = 0;
    for (int i = 0; i < t->n; i++)
        for (int j = i + 1; j < t->n; j++)
            if (t->e[i].used && t->e[j].used && t->e[i].start == t->e[j].start) {
                if (t->e[j].len > t->e[i].len) t->e[i].len = t->e[j].len;
                t->e[j].used = 0; m++;
            }
    return m;
}
