#include "pfdb.h"

int pfdb_open(pfdb_t *m, long pid, long page_size, int nframes, pfdb_backend_t db) {
    if (m == NULL) return PFDB_FAIL;
    int rc = pf_init_ex(&m->pt, page_size, nframes);
    if (rc != PF_OK) return PFDB_FAIL;
    m->db = db;
    m->pid = pid;
    return PFDB_OK;
}

void pfdb_close(pfdb_t *m) {
    if (m == NULL) return;
    pf_destroy(&m->pt);
}

int pfdb_map(pfdb_t *m, long addr) {
    int rc = pf_map(&m->pt, addr);
    if (rc == PF_OK && m->db.put != NULL) {
        pfdb_row_t row = { m->pid, pf_pfn(&m->pt, addr), pf_frame(&m->pt, addr) };
        if (m->db.put(m->db.ctx, &row) != 1) return PFDB_FAIL;
    }
    return rc;                 /* PF_DUPLICATE / PF_FULL 时不写库，条数不膨胀 */
}

int pfdb_load(pfdb_t *m) {
    if (m == NULL || m->db.count == NULL || m->db.get_at == NULL) return PFDB_FAIL;
    int rows = m->db.count(m->db.ctx, m->pid);
    for (int i = 0; i < rows; i++) {
        pfdb_row_t row;
        if (m->db.get_at(m->db.ctx, m->pid, i, &row) != 1) return PFDB_FAIL;
        int rc = pf_restore(&m->pt, row.pfn, row.frame);   /* 库内重复记录也不会重建两次 */
        if (rc != PF_OK && rc != PF_DUPLICATE) return PFDB_FAIL;
    }
    return PFDB_OK;
}

int pfdb_db_rows(const pfdb_t *m) {
    if (m == NULL || m->db.count == NULL) return 0;
    return m->db.count(m->db.ctx, m->pid);
}

int pfdb_mapped(const pfdb_t *m) {
    return m ? pf_mapped_count(&m->pt) : 0;
}
