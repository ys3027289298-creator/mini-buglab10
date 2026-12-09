#ifndef FM_MEMDB_H
#define FM_MEMDB_H
#include "fmdb.h"
#include <stdlib.h>
#include <string.h>

/*
 * 测试用内存“区间表数据库”后端：一个动态行数组，实现 fmdb_backend_t
 * 三个回调，语义与 SQL 表 fm_interval 对齐（(file_id,seq) 唯一）。
 */
typedef struct {
    fmdb_row_t *rows;
    size_t n;
    size_t cap;
} fmmemdb_t;

static inline void fmmem_init(fmmemdb_t *m) { m->rows = NULL; m->n = 0; m->cap = 0; }
static inline void fmmem_free(fmmemdb_t *m) { free(m->rows); m->rows = NULL; m->n = m->cap = 0; }

static inline int fmmem_put(void *ctx, const fmdb_row_t *row) {
    fmmemdb_t *m = (fmmemdb_t *)ctx;
    for (size_t i = 0; i < m->n; i++)
        if (m->rows[i].file_id == row->file_id && m->rows[i].seq == row->seq)
            return 0; /* 重复主键 */
    if (m->n == m->cap) {
        size_t nc = m->cap == 0 ? 16 : m->cap * 2;
        fmdb_row_t *p = (fmdb_row_t *)realloc(m->rows, nc * sizeof(fmdb_row_t));
        if (p == NULL) return -1;
        m->rows = p;
        m->cap = nc;
    }
    m->rows[m->n++] = *row;
    return 1;
}

static inline int fmmem_count(void *ctx, long file_id) {
    fmmemdb_t *m = (fmmemdb_t *)ctx;
    int c = 0;
    for (size_t i = 0; i < m->n; i++)
        if (m->rows[i].file_id == file_id) c++;
    return c;
}

static inline int fmmem_get_at(void *ctx, long file_id, int idx, fmdb_row_t *out) {
    fmmemdb_t *m = (fmmemdb_t *)ctx;
    int k = 0;
    for (size_t i = 0; i < m->n; i++) {
        if (m->rows[i].file_id != file_id) continue;
        if (k == idx) { *out = m->rows[i]; return 1; }
        k++;
    }
    return 0;
}

static inline fmdb_backend_t fmmem_backend(fmmemdb_t *m) {
    fmdb_backend_t b;
    b.put = fmmem_put;
    b.count = fmmem_count;
    b.get_at = fmmem_get_at;
    b.ctx = m;
    return b;
}

#endif /* FM_MEMDB_H */
