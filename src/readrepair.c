#include "readrepair.h"
void rr_init(rr_t *r, int copies) { r->bad = 0; r->repaired = 0; r->copies = copies; }
int rr_read(rr_t *r) {
    /* 读到坏的直接返回失败，没有走修复 */
    if (r->bad) return 0;
    return 1;
}
int rr_repair(rr_t *r) {
    /* 修复时不消耗副本，修复次数不受副本数限制 */
    r->bad = 0; r->repaired++;
    return 1;
}
