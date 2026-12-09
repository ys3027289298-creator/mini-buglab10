#include <stddef.h>
/* 换入：把页从交换区读回。 */
typedef struct { int slot; int inmem; } sw_t;

/* 交换槽表：记哪些槽被占着。 */
typedef struct {
    int nslots;          /* 槽数 */
    int used;            /* 已占用的槽数 */
    unsigned char *occ;  /* occ[i] != 0 表示槽 i 被占 */
} swtab_t;

void sw_init(sw_t *s);
int  swtab_init(swtab_t *t, int nslots);
void swtab_destroy(swtab_t *t);
int  sw_out(swtab_t *t, sw_t *s, int slot);
int  sw_in(swtab_t *t, sw_t *s);
int  swtab_used(const swtab_t *t);
