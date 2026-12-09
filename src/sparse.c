#include "sparse.h"
#include <limits.h>

/* 数据区读到的占位字节：与空洞读出的零区分开（真实内容在对象存储里）。 */
#define SP_DATA_BYTE 0xAB

void sp_init(sp_t *f) {
    f->size = 0;
    f->npages = 0;
    for (int i = 0; i < SP_HSLOT; i++) { f->tab[i].used = 0; f->tab[i].map = 0; }
}

/* 找页号 key 所在槽；create 为 1 时在缺失时建条目，找不到空位返回 -1。 */
static int sp_find(sp_t *f, long key, int create) {
    unsigned long h = (unsigned long)key * 0x9E3779B97F4A7C15UL;
    unsigned long mask = SP_HSLOT - 1;
    for (unsigned long step = 0; step < SP_HSLOT; step++) {
        int i = (int)((h + step) & mask);
        if (!f->tab[i].used) {
            if (!create) return -1;
            f->tab[i].used = 1;
            f->tab[i].key = key;
            f->tab[i].map = 0;
            f->npages++;
            return i;
        }
        if (f->tab[i].key == key) return i;
    }
    return -1; /* 表满 */
}

static const sp_page *sp_lookup(const sp_t *f, long key) {
    unsigned long h = (unsigned long)key * 0x9E3779B97F4A7C15UL;
    unsigned long mask = SP_HSLOT - 1;
    for (unsigned long step = 0; step < SP_HSLOT; step++) {
        int i = (int)((h + step) & mask);
        if (!f->tab[i].used) return NULL;
        if (f->tab[i].key == key) return &f->tab[i];
    }
    return NULL;
}

int sp_write(sp_t *f, long off, long len) {
    if (off < 0 || len <= 0) return len == 0 ? 1 : 0;
    if (off > LONG_MAX - len) return 0; /* 防 off+len 溢出 */

    long end = off + len;
    long first_sub = off / SP_SUB;
    long last_sub  = (end - 1) / SP_SUB;

    /* 只遍历真正写到的子槽，跳过中间的空洞；len 与写量同阶，与跨度无关。 */
    for (long g = first_sub; g <= last_sub; g++) {
        int slot = sp_find(f, g / SP_SUBS, 1);
        if (slot < 0) return 0;
        f->tab[slot].map |= (unsigned char)(1u << (g % SP_SUBS));
    }

    if (end > f->size) f->size = end; /* 逻辑大小按最后写入位置算 */
    return 1;
}

long sp_alloc_bytes(const sp_t *f) {
    long bytes = 0;
    for (int i = 0; i < SP_HSLOT; i++)
        if (f->tab[i].used) {
            unsigned char m = f->tab[i].map;
            bytes += (long)__builtin_popcount((unsigned)m) * SP_SUB;
        }
    return bytes;
}

long sp_alloc_blocks(const sp_t *f, int blk) {
    if (blk < SP_PAGE) return -1;

    /*
     * 每个已写页至少跨一个上报块，最多两页落到同一块（4KiB 页，块 >= 4KiB），
     * 故去重集合开 2*npages 即足够；块号非负，用 -1 做空槽标记。
     */
    int cap = f->npages * 2;
    if (cap == 0) return 0;

    long *seen;
    long stackbuf[64];
    if ((long)cap <= (long)(sizeof(stackbuf) / sizeof(stackbuf[0]))) {
        seen = stackbuf;
    } else {
        seen = (long *)__builtin_alloca((size_t)cap * sizeof(long));
    }
    for (int i = 0; i < cap; i++) seen[i] = -1;

    long count = 0;
    for (int i = 0; i < SP_HSLOT; i++) {
        if (!f->tab[i].used) continue;
        long blockno = (f->tab[i].key * SP_PAGE) / blk;
        /* 在去重集合里线性探测，空槽即首次出现的块。cap 为正，用无符号取模。 */
        unsigned long ucap = (unsigned long)cap;
        int h = (int)(((unsigned long)blockno * 0x9E3779B9U) % ucap);
        while (seen[h] != -1 && seen[h] != blockno) h = (int)(((unsigned long)h + 1) % ucap);
        if (seen[h] == -1) { seen[h] = blockno; count++; }
    }
    return count;
}

long sp_size(const sp_t *f) { return f->size; }

int sp_is_hole(const sp_t *f, long off) {
    if (off < 0 || off >= f->size) return 1;
    const sp_page *p = sp_lookup(f, off / SP_PAGE);
    if (!p) return 1;
    return (p->map & (1u << ((off / SP_SUB) % SP_SUBS))) ? 0 : 1;
}

int sp_read(const sp_t *f, long off, void *buf, long len) {
    if (off < 0 || len < 0 || buf == NULL) return 0;
    unsigned char *out = (unsigned char *)buf;
    for (long i = 0; i < len; i++)
        out[i] = sp_is_hole(f, off + i) ? 0 : SP_DATA_BYTE;
    return 1;
}
