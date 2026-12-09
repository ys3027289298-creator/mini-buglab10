#include "pagefault.h"
void pf_init(pft_t *t) { t->n = 0; }
int pf_map(pft_t *t, long addr) {
    if (t->n >= PF) return 0;
    /* 地址直接当键，没按页对齐，同一页的两个地址映射两次 */
    t->e[t->n].addr = addr; t->e[t->n].mapped = 1; t->n++;
    return 1;
}
int pf_present(const pft_t *t, long addr) {
    for (int i = 0; i < t->n; i++) if (t->e[i].addr == addr) return 1;
    return 0;
}
