#include <stddef.h>
/* 分配位图：记哪些块被占。 */
#define AM 64
typedef struct { unsigned char bm[AM / 8]; } am_t;
void am_init(am_t *m);
int  am_alloc(am_t *m, int n);
int  am_free(am_t *m, int from, int n);
int  am_used(const am_t *m);
