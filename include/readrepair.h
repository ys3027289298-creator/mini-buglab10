#include <stddef.h>
/* 读修复：读到坏块时从副本修复。 */
typedef struct { int bad; int repaired; int copies; } rr_t;
void rr_init(rr_t *r, int copies);
int  rr_read(rr_t *r);
int  rr_repair(rr_t *r);
