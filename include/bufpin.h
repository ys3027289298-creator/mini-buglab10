#include <stddef.h>
/* 缓冲钉住：钉住的缓冲不能被换出。 */
#define BP 8
typedef struct { int pinned; int dirty; int used; } bpent_t;
typedef struct { bpent_t e[BP]; } bpt_t;
void bp_init(bpt_t *t);
int  bp_pin(bpt_t *t, int i);
int  bp_unpin(bpt_t *t, int i);
int  bp_evict(bpt_t *t);
