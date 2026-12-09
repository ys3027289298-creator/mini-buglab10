#include <stddef.h>
/* 写屏障：刷之前保证之前的写都到达。 */
typedef struct { int pending; unsigned long last; } wb_t;
void wb_init(wb_t *w);
void wb_write(wb_t *w, unsigned long sec);
int  wb_barrier(wb_t *w);
unsigned long wb_last(const wb_t *w);
