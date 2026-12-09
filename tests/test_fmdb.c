#include <stdio.h>
#include "fmdb.h"
#include "fm_memdb.h"
#include "check.h"

/*
 * 区间表落数据库：fmdb_add 同时写内存映射与后端区间表；
 * 关闭句柄后用同一个后端重新 open + fmdb_load，映射完整还原，
 * 接缝归属、区间计数与数据库行数一致。
 */
int main(void) {
    fmmemdb_t db;
    fmmem_init(&db);
    fmdb_backend_t be = fmmem_backend(&db);

    /* ---- 第一次“服务启动”：建表/写入 5 个区间 ---- */
    fmdb_t m;
    CHECK(fmdb_open(&m, 7, be) == FMDB_OK);
    CHECK(fmdb_add(&m, 0, 100, 10) == FMDB_OK);
    CHECK(fmdb_add(&m, 100, 100, 20) == FMDB_OK);   /* 接缝 100 -> 块 20 */
    CHECK(fmdb_add(&m, 200, 1, 30) == FMDB_OK);      /* 1 字节段 */
    CHECK(fmdb_add(&m, 201, 4096, 31) == FMDB_OK);
    CHECK(fmdb_add(&m, 4297, 1048576, 32) == FMDB_OK); /* 1MiB 段 */
    CHECK(fmdb_build(&m) == FMDB_OK);
    CHECK(fmdb_count(&m) == 5);
    CHECK(fmmem_count(&db, 7) == 5);

    const fmt_t *map = fmdb_map(&m);
    CHECK(fm_lookup64(map, 100) == 20);
    CHECK(fm_lookup64(map, 200) == 30);
    CHECK(fm_lookup64(map, 201) == 31);   /* 接缝 201（1 字节段的起点）归该段 */
    CHECK(fm_lookup64(map, 4297) == 32);
    CHECK(fm_lookup64(map, 4297 + 1048576 - 1) == 32);
    CHECK(fm_lookup64(map, 4297 + 1048576) == -1); /* 表尾 */
    fmdb_close(&m);

    /* ---- 模拟重启：新句柄从数据库区间表装载 ---- */
    fmdb_t m2;
    CHECK(fmdb_open(&m2, 7, be) == FMDB_OK);
    CHECK(fmdb_load(&m2) == FMDB_OK);
    CHECK(fmdb_count(&m2) == 5);
    const fmt_t *m2map = fmdb_map(&m2);
    CHECK(fm_count(m2map) == 5);
    CHECK(fm_lookup64(m2map, 100) == 20);
    CHECK(fm_lookup64(m2map, 99) == 10);
    CHECK(fm_lookup64(m2map, 200) == 30);
    CHECK(fm_lookup64(m2map, 201) == 31);
    CHECK(fm_lookup64(m2map, 3000) == 31);
    CHECK(fm_lookup64(m2map, 4296) == 31);  /* 段3 [201,4297) 的尾字节 */
    CHECK(fm_lookup64(m2map, 4297) == 32);  /* 接缝 4297 归 1MiB 段 */
    CHECK(fm_lookup64(m2map, 1000000) == 32);
    CHECK(fm_lookup64(m2map, 4297 + 1048576) == -1); /* 整表末尾 1052873 */
    CHECK(fm_lookup64(m2map, 1432673) == -1);        /* 表尾之后 */

    /* 数据库行内容逐行核对（seq/start/len/phys）。 */
    fmdb_row_t r0, r4;
    CHECK(be.get_at(be.ctx, 7, 0, &r0) == 1);
    CHECK(r0.file_id == 7 && r0.seq == 0 && r0.start == 0 && r0.len == 100 && r0.phys == 10);
    CHECK(be.get_at(be.ctx, 7, 4, &r4) == 1);
    CHECK(r4.start == 4297 && r4.len == 1048576 && r4.phys == 32);
    CHECK(be.get_at(be.ctx, 7, 5, &r0) == 0); /* 越界 idx */

    /* 非法后端必须拒绝打开。 */
    fmdb_t bad;
    CHECK(fmdb_open(&bad, 1, (fmdb_backend_t){0}) == FMDB_FAIL);

    fmdb_close(&m2);
    fmmem_free(&db);

    if (check_fails == 0)
        printf("FMDB: PASS —— 区间表 5 行落库、重启装载还原、接缝语义保持\n");
    CHECK_SUMMARY("fiemap-fmdb");
}
