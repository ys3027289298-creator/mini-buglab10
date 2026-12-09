#include "holefill.h"
void hf_init(hft_t *t) { t->n = 0; }
int hf_add(hft_t *t, long off, long len) {
    if (t->n >= HF) return 0;
    t->e[t->n].off = off; t->e[t->n].len = len; t->e[t->n].filled = 0; t->n++;
    return 1;
}
int hf_fill(hft_t *t, long off, long len) {
    int done = 0;
    /* 只判完全覆盖，部分重叠的空洞不补，读出来是旧内容 */
    for (int i = 0; i < t->n; i++)
        if (t->e[i].off >= off && t->e[i].off + t->e[i].len <= off + len) { t->e[i].filled = 1; done++; }
    return done;
}
