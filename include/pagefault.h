#include <stddef.h>
/* 页错误：缺页时按页号映射。 */
#define PF 16
typedef struct { long addr; int mapped; } pfg_t;
typedef struct { pfg_t e[PF]; int n; } pft_t;
void pf_init(pft_t *t);
int  pf_map(pft_t *t, long addr);
int  pf_present(const pft_t *t, long addr);
