#include "sparse.h"
void sp_init(sp_t *f) { f->size = 0; f->alloc = 0; }
int sp_write(sp_t *f, long off, long len) {
    if (off < 0 || len < 0) return 0;
    /* 写的时候把空洞也算了块，稀疏文件不稀疏 */
    if (off + len > f->size) { f->alloc += (off + len - f->size); f->size = off + len; }
    return 1;
}
long sp_alloc_blocks(const sp_t *f, int blk) { return f->alloc / blk; }
