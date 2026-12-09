#include "fmstore.h"
#include <stdlib.h>
#include <string.h>

int fm_vol_init(fmvolume_t *v, size_t total_bytes, size_t blk_size) {
    if (v == NULL || total_bytes == 0 || blk_size == 0) return 0;
    if (total_bytes % blk_size != 0) return 0;
    v->data = (unsigned char *)calloc(1, total_bytes);
    if (v->data == NULL) return 0;
    v->size = total_bytes;
    v->blk_size = blk_size;
    return 1;
}

void fm_vol_destroy(fmvolume_t *v) {
    if (v == NULL) return;
    free(v->data);
    v->data = NULL;
    v->size = 0;
    v->blk_size = 0;
}

long fm_phys_addr(const fmvolume_t *v, const fment_t *ent, long off) {
    if (v == NULL || ent == NULL || off < ent->start) return -1;
    long local = off - ent->start;
    if (local < 0 || local >= ent->len) return -1;
    /* phys 必须是卷内合法块号，防止 phys*blk_size 溢出/越界。 */
    if (ent->phys < 0 || (size_t)ent->phys > v->size / v->blk_size) return -1;
    long pa = ent->phys * (long)v->blk_size + local;
    if (pa < 0 || (size_t)pa >= v->size) return -1;
    return pa;
}

int fm_read_byte(const fmvolume_t *v, const fmt_t *m, long off, unsigned char *out) {
    if (out == NULL) return -1;
    fment_t ent;
    if (!fm_find(m, off, &ent)) return -1;
    long pa = fm_phys_addr(v, &ent, off);
    if (pa < 0) return -1;
    *out = v->data[pa];
    return 0;
}

int fm_write_byte(const fmvolume_t *v, const fmt_t *m, long off, unsigned char b) {
    fment_t ent;
    if (!fm_find(m, off, &ent)) return -1;
    long pa = fm_phys_addr(v, &ent, off);
    if (pa < 0) return -1;
    v->data[pa] = b;
    return 0;
}

/*
 * 按当前偏移所在区间拷贝一段，返回本次在该区间内可连续处理的字节数。
 * 调用方保证 cur 已被 fm_find 命中。
 */
static size_t segment_len(const fment_t *ent, long cur, size_t want) {
    long local = cur - ent->start;
    size_t avail = (size_t)(ent->len - local);
    return avail < want ? avail : want;
}

long fm_read_at(const fmvolume_t *v, const fmt_t *m, long off, void *buf, size_t n) {
    if (v == NULL || m == NULL || buf == NULL || n == 0 || off < 0) return -1;
    unsigned char *dst = (unsigned char *)buf;
    long cur = off;
    size_t remain = n;
    while (remain > 0) {
        fment_t ent;
        if (!fm_find(m, cur, &ent)) return -1; /* 空洞 / 表外 */
        size_t seg = segment_len(&ent, cur, remain);
        long pa = fm_phys_addr(v, &ent, cur);
        if (pa < 0 || (size_t)pa + seg > v->size) return -1;
        memcpy(dst, v->data + pa, seg);
        dst += seg;
        remain -= seg;
        cur += (long)seg;
    }
    return (long)n;
}

long fm_write_at(fmvolume_t *v, const fmt_t *m, long off, const void *buf, size_t n) {
    if (v == NULL || m == NULL || buf == NULL || n == 0 || off < 0) return -1;
    const unsigned char *src = (const unsigned char *)buf;
    long cur = off;
    size_t remain = n;
    while (remain > 0) {
        fment_t ent;
        if (!fm_find(m, cur, &ent)) return -1;
        size_t seg = segment_len(&ent, cur, remain);
        long pa = fm_phys_addr(v, &ent, cur);
        if (pa < 0 || (size_t)pa + seg > v->size) return -1;
        memcpy(v->data + pa, src, seg);
        src += seg;
        remain -= seg;
        cur += (long)seg;
    }
    return (long)n;
}
