#include <stddef.h>
/* 文件区间映射：按偏移查落在哪个区间。 */
#define FM 16
typedef struct { long start; long len; int phys; int used; } fment_t;
typedef struct { fment_t e[FM]; int n; } fmt_t;
void fm_init(fmt_t *t);
int  fm_add(fmt_t *t, long start, long len, int phys);
int  fm_lookup(const fmt_t *t, long off);
