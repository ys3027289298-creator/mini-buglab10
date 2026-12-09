#include <stddef.h>
/* 段合并：相邻段合并，段数减少。 */
#define SG 8
typedef struct { long start; long len; int used; } sgent_t;
typedef struct { sgent_t e[SG]; int n; } sgt_t;
void sg_init(sgt_t *t);
int  sg_add(sgt_t *t, long start, long len);
int  sg_merge(sgt_t *t);
