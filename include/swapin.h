#include <stddef.h>
/* 换入：把页从交换区读回。 */
typedef struct { int slot; int inmem; } sw_t;
void sw_init(sw_t *s);
int  sw_out(sw_t *s, int slot);
int  sw_in(sw_t *s);
