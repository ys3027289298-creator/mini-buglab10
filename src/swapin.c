#include "swapin.h"
void sw_init(sw_t *s) { s->slot = -1; s->inmem = 1; }
int sw_out(sw_t *s, int slot) { s->slot = slot; s->inmem = 0; return 1; }
int sw_in(sw_t *s) {
    /* 换入之后不把 slot 清掉，下一次换出以为还在交换区 */
    s->inmem = 1;
    return 1;
}
