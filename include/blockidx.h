#include <stddef.h>
/* 块索引：按逻辑块号查物理块号。 */
#define BI 32
typedef struct { long logic; long phys; int used; } bient_t;
typedef struct { bient_t e[BI]; int n; } bitab_t;
void bi_init(bitab_t *t);
int  bi_set(bitab_t *t, long logic, long phys);
long bi_get(const bitab_t *t, long logic);
