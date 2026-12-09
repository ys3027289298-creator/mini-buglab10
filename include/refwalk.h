#include <stddef.h>
/* 引用遍历：按引用关系找可达对象。 */
#define RW 8
typedef struct { int from; int to; } rwlink_t;
typedef struct { rwlink_t e[16]; int n; } rwt_t;
void rw_init(rwt_t *t);
int  rw_link(rwt_t *t, int from, int to);
int  rw_reachable(const rwt_t *t, int start, int obj);
