#include "fmdb.h"

int fmdb_open(fmdb_t *m, long file_id, fmdb_backend_t db) {
    if (m == NULL || db.put == NULL || db.count == NULL || db.get_at == NULL)
        return FMDB_FAIL;
    fm_init(&m->map);
    m->db = db;
    m->file_id = file_id;
    m->seq = 0;
    return FMDB_OK;
}

void fmdb_close(fmdb_t *m) {
    if (m == NULL) return;
    fm_destroy(&m->map);
    m->db.put = NULL;
    m->db.count = NULL;
    m->db.get_at = NULL;
    m->db.ctx = NULL;
}

int fmdb_add(fmdb_t *m, long start, long len, long phys) {
    if (m == NULL) return FMDB_FAIL;
    if (fm_add(&m->map, start, len, phys) != 1) return FMDB_FAIL;

    fmdb_row_t row;
    row.file_id = m->file_id;
    row.seq = m->seq++;
    row.start = start;
    row.len = len;
    row.phys = phys;

    int rc = m->db.put(m->db.ctx, &row);
    if (rc != 1) return FMDB_FAIL; /* 后端拒绝或 (file,seq) 重复 */
    return FMDB_OK;
}

int fmdb_build(fmdb_t *m) {
    if (m == NULL) return 0;
    return fm_build(&m->map);
}

int fmdb_load(fmdb_t *m) {
    if (m == NULL || m->db.count == NULL || m->db.get_at == NULL) return FMDB_FAIL;

    int rows = m->db.count(m->db.ctx, m->file_id);
    if (rows < 0) return FMDB_FAIL;

    /* 重建：丢弃当前内存表，按数据库行重新装载。 */
    fm_destroy(&m->map);
    fm_init(&m->map);
    m->seq = 0;

    for (int i = 0; i < rows; i++) {
        fmdb_row_t row;
        if (m->db.get_at(m->db.ctx, m->file_id, i, &row) != 1) return FMDB_FAIL;
        if (fm_add(&m->map, row.start, row.len, row.phys) != 1) return FMDB_FAIL;
        m->seq++;
    }
    return fm_build(&m->map) ? FMDB_OK : FMDB_FAIL;
}

long fmdb_count(const fmdb_t *m) { return m == NULL ? 0 : fm_count(&m->map); }

const fmt_t *fmdb_map(const fmdb_t *m) { return m == NULL ? NULL : &m->map; }
