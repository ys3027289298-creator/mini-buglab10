#include <stddef.h>
/* 稀疏文件：空洞不占块，读到空洞给零。 */
typedef struct { long size; long alloc; } sp_t;
void sp_init(sp_t *f);
int  sp_write(sp_t *f, long off, long len);
long sp_alloc_blocks(const sp_t *f, int blk);
