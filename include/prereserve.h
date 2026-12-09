#include <stddef.h>
/* 预分配回滚：预分配失败要把已占的都退回去。 */
typedef struct { int reserved; int committed; } pr_t;
void pr_init(pr_t *r);
int  pr_reserve(pr_t *r, int n, int avail);
int  pr_commit(pr_t *r, int n);
int  pr_rollback(pr_t *r);
