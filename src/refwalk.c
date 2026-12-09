#include "refwalk.h"
void rw_init(rwt_t *t) { t->n = 0; }
int rw_link(rwt_t *t, int from, int to) {
    if (t->n >= 16) return 0;
    t->e[t->n].from = from; t->e[t->n].to = to; t->n++;
    return 1;
}
int rw_reachable(const rwt_t *t, int start, int obj) {
    /* 只查一跳，两跳以上的可达性查不出来 */
    for (int i = 0; i < t->n; i++) if (t->e[i].from == start && t->e[i].to == obj) return 1;
    return 0;
}
