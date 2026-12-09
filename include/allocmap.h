#include <stddef.h>
/* 分配位图：记哪些块被占。AM 为块总数，可在编译期 -DAM=... 覆盖，须为正。 */
#ifndef AM
#define AM 64
#endif
typedef struct { unsigned char bm[(AM + 7) / 8]; } am_t;
void am_init(am_t *m);
int  am_alloc(am_t *m, int n);
/* 释放成功返回 1；起点为负、长度为负或区间越过位图末尾时拒绝，返回 0 且位图不变 */
int  am_free(am_t *m, int from, int n);
int  am_used(const am_t *m);
