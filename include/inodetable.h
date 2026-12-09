#include <stddef.h>
/* 节点表：按号取节点。 */
#define IT 32
typedef struct { int used; int mode; long size; } itent_t;
typedef struct { itent_t e[IT]; } itt_t;
void it_init(itt_t *t);
int  it_alloc(itt_t *t);
int  it_size(const itt_t *t, int no, long *size);
