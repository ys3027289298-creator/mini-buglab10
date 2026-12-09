#include "pfdb.h"
#include "check.h"
#include <stdlib.h>
#include <string.h>

/* 内存假数据库：实现 pfdb_backend_t 三个接口，模拟映射表落库。 */
#define MAXROWS 20000
typedef struct { pfdb_row_t r[MAXROWS]; int n; } memdb_t;

static int mem_put(void *ctx, const pfdb_row_t *row) {
    memdb_t *m = ctx;
    for (int i = 0; i < m->n; i++)
        if (m->r[i].pid == row->pid && m->r[i].pfn == row->pfn) return 0; /* 去重 */
    if (m->n >= MAXROWS) return -1;
    m->r[m->n++] = *row;
    return 1;
}
static int mem_count(void *ctx, long pid) {
    memdb_t *m = ctx; int c = 0;
    for (int i = 0; i < m->n; i++) if (m->r[i].pid == pid) c++;
    return c;
}
static int mem_get(void *ctx, long pid, int idx, pfdb_row_t *out) {
    memdb_t *m = ctx; int c = 0;
    for (int i = 0; i < m->n; i++)
        if (m->r[i].pid == pid) { if (c++ == idx) { *out = m->r[i]; return 1; } }
    return 0;
}

int main(void) {
    memdb_t db; db.n = 0;
    pfdb_backend_t be = { mem_put, mem_count, mem_get, &db };

    pfdb_t m;
    CHECK(pfdb_open(&m, 42, PF_4K, 10000, be) == PFDB_OK);

    /* 一万页，每页重复缺页多次：库里条数必须正好等于页数 */
    for (int p = 0; p < 10000; p++) pfdb_map(&m, (long)p * PF_4K);
    for (int rep = 0; rep < 3; rep++)
        for (int p = 0; p < 10000; p++)
            CHECK(pfdb_map(&m, (long)p * PF_4K + 50 + rep) == PF_DUPLICATE);
    CHECK(pfdb_mapped(&m) == 10000);
    CHECK(pfdb_db_rows(&m) == 10000);

    /* 模拟重启：新建空页表，从数据库把页表记录装回来，框号沿用 */
    pfdb_t m2;
    CHECK(pfdb_open(&m2, 42, PF_4K, 10000, be) == PFDB_OK);
    CHECK(pfdb_mapped(&m2) == 0);
    CHECK(pfdb_load(&m2) == PFDB_OK);
    CHECK(pfdb_mapped(&m2) == 10000);
    for (int p = 0; p < 10000; p += 257) {
        long addr = (long)p * PF_4K + 123;
        CHECK(pf_present(&m2.pt, addr) == 1);
        CHECK(pf_frame(&m2.pt, addr) == p);   /* 数据库里记录的框号被还原 */
    }
    CHECK(pfdb_load(&m2) == PFDB_OK);         /* 重复加载也不会重建两次 */
    CHECK(pfdb_mapped(&m2) == 10000);

    pfdb_close(&m);
    pfdb_close(&m2);
    CHECK_SUMMARY("pfdb-persist");
}
