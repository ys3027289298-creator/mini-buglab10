#include <stddef.h>
/* 写盘队列：按扇区号排队，合并相邻的写。 */
#define WQ 16
typedef struct { unsigned long sec; int len; int used; } wqent_t;
typedef struct { wqent_t e[WQ]; int n; } wqt_t;
void wq_init(wqt_t *t);
int  wq_add(wqt_t *t, unsigned long sec, int len);
int  wq_merge(wqt_t *t);
