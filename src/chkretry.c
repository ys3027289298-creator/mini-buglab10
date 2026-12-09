#include "chkretry.h"

void cr_init(cr_t *c, int max) {
    c->tries = 0;
    c->max = max < 1 ? 1 : max;
    c->bad = 0;
    c->glitch = 0;
}

/* 一次读：最多试 max 次，某次校验通过即成功返回；
 * 连续 max 次都坏才判失败。重试只重读，不改变数据。 */
int cr_read(cr_t *c) {
    c->tries = 0;
    while (c->tries < c->max) {
        c->tries++;
        if (c->bad) continue;              /* 永久坏块：每次都坏 */
        if (c->glitch > 0) { c->glitch--; continue; } /* 瞬时故障，重读即消 */
        return 1;                          /* 校验通过 */
    }
    return 0;
}

int cr_tries(const cr_t *c) { return c->tries; }
