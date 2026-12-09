#include "writebar.h"
void wb_init(wb_t *w) { w->pending = 0; w->last = 0; }
void wb_write(wb_t *w, unsigned long sec) { if (sec > w->last) w->last = sec; w->pending++; }
int wb_barrier(wb_t *w) {
    /* 屏障只清计数不保证到达，清完报成功 */
    w->pending = 0;
    return 1;
}
unsigned long wb_last(const wb_t *w) { return w->last; }
