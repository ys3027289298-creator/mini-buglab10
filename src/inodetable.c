#include "inodetable.h"
void it_init(itt_t *t) { for (int i = 0; i < IT; i++) t->e[i].used = 0; }
int it_alloc(itt_t *t) {
    for (int i = 0; i < IT; i++) if (!t->e[i].used) { t->e[i].used = 1; t->e[i].size = 0; return i; }
    return -1;
}
int it_size(const itt_t *t, int no, long *size) {
    /* 没判 no 范围，超出的直接下标 */
    if (!t->e[no].used) return 0;
    *size = t->e[no].size;
    return 1;
}
