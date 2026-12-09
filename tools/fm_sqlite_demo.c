/*
 * 真实数据库落库验证：用 SQLite 的 fm_interval 表承载区间表，
 * 通过 fmdb_backend_t 注入 SQLite 后端，走完
 *   建表 -> 写入 5 个区间 -> 关闭 -> 重新打开 -> fmdb_load 还原
 *   -> 接缝/表尾查询 的完整闭环。
 *
 * 构建：make sqlite-demo  （链接 -lsqlite3）
 * 运行：build/tools/fm_sqlite_demo [db_path]
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include "fmdb.h"

typedef struct { sqlite3 *db; } sql_ctx_t;

static int sql_put(void *ctx, const fmdb_row_t *r) {
    sqlite3 *db = ((sql_ctx_t *)ctx)->db;
    const char *sql =
        "INSERT OR IGNORE INTO fm_interval"
        "(file_id,seq,start_off,len_bytes,phys_block) VALUES(?,?,?,?,?)";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int64(st, 1, r->file_id);
    sqlite3_bind_int64(st, 2, r->seq);
    sqlite3_bind_int64(st, 3, r->start);
    sqlite3_bind_int64(st, 4, r->len);
    sqlite3_bind_int64(st, 5, r->phys);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) return -1;
    return sqlite3_changes(db) == 1 ? 1 : 0;
}

static int sql_count(void *ctx, long file_id) {
    sqlite3 *db = ((sql_ctx_t *)ctx)->db;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT COUNT(*) FROM fm_interval WHERE file_id=?", -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_int64(st, 1, file_id);
    int rows = 0;
    if (sqlite3_step(st) == SQLITE_ROW) rows = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return rows;
}

static int sql_get_at(void *ctx, long file_id, int idx, fmdb_row_t *out) {
    sqlite3 *db = ((sql_ctx_t *)ctx)->db;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT file_id,seq,start_off,len_bytes,phys_block FROM fm_interval"
            " WHERE file_id=? ORDER BY seq ASC LIMIT 1 OFFSET ?", -1, &st, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_int64(st, 1, file_id);
    sqlite3_bind_int(st, 2, idx);
    int rc = sqlite3_step(st);
    if (rc != SQLITE_ROW) { sqlite3_finalize(st); return 0; }
    out->file_id = sqlite3_column_int64(st, 0);
    out->seq = sqlite3_column_int64(st, 1);
    out->start = sqlite3_column_int64(st, 2);
    out->len = sqlite3_column_int64(st, 3);
    out->phys = sqlite3_column_int64(st, 4);
    sqlite3_finalize(st);
    return 1;
}

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { g_fail++; printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); } } while (0)

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "build/fm_interval.db";
    remove(path); /* 演示每次从空库开始 */

    sqlite3 *db = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        printf("sqlite open failed: %s\n", sqlite3_errmsg(db));
        return 2;
    }
    const char *ddl =
        "CREATE TABLE fm_interval ("
        "  file_id    INTEGER NOT NULL,"
        "  seq        INTEGER NOT NULL,"
        "  start_off  INTEGER NOT NULL,"
        "  len_bytes  INTEGER NOT NULL,"
        "  phys_block INTEGER NOT NULL,"
        "  PRIMARY KEY (file_id, seq)"
        ")";
    char *err = NULL;
    if (sqlite3_exec(db, ddl, NULL, NULL, &err) != SQLITE_OK) {
        printf("DDL failed: %s\n", err ? err : "?");
        sqlite3_free(err);
        return 2;
    }
    printf("sqlite: table fm_interval ready at %s\n", path);

    sql_ctx_t sx = { db };
    fmdb_backend_t be = { sql_put, sql_count, sql_get_at, &sx };

    /* ---- 写入 ---- */
    fmdb_t m;
    CHECK(fmdb_open(&m, 42, be) == FMDB_OK);
    CHECK(fmdb_add(&m, 0, 100, 10) == FMDB_OK);
    CHECK(fmdb_add(&m, 100, 100, 20) == FMDB_OK);
    CHECK(fmdb_add(&m, 200, 200, 30) == FMDB_OK);
    CHECK(fmdb_add(&m, 400, 1, 40) == FMDB_OK);
    CHECK(fmdb_add(&m, 401, 1048576, 41) == FMDB_OK);
    CHECK(fmdb_build(&m) == FMDB_OK);
    CHECK(fmdb_count(&m) == 5);
    fmdb_close(&m);

    /* 直接用 SQL 核对表内行数与接缝行。 */
    sqlite3_stmt *st;
    CHECK(sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM fm_interval", -1, &st, NULL) == SQLITE_OK);
    sqlite3_step(st);
    printf("sqlite: SELECT COUNT(*) FROM fm_interval = %d\n", sqlite3_column_int(st, 0));
    CHECK(sqlite3_column_int(st, 0) == 5);
    sqlite3_finalize(st);

    /* ---- 重新打开（模拟服务重启）并装载 ---- */
    fmdb_t m2;
    CHECK(fmdb_open(&m2, 42, be) == FMDB_OK);
    CHECK(fmdb_load(&m2) == FMDB_OK);
    CHECK(fmdb_count(&m2) == 5);
    const fmt_t *mp = fmdb_map(&m2);
    CHECK(fm_lookup64(mp, 100) == 20);   /* 接缝归后段（SQLite 还原后同样正确） */
    CHECK(fm_lookup64(mp, 0) == 10);
    CHECK(fm_lookup64(mp, 99) == 10);
    CHECK(fm_lookup64(mp, 200) == 30);
    CHECK(fm_lookup64(mp, 400) == 40);   /* 1 字节段起点接缝 */
    CHECK(fm_lookup64(mp, 401) == 41);
    CHECK(fm_lookup64(mp, 401 + 1048575) == 41);
    CHECK(fm_lookup64(mp, 401 + 1048576) == -1);
    printf("sqlite: reload + seam lookups: off=100 -> %ld (expect 20)\n", fm_lookup64(mp, 100));
    fmdb_close(&m2);
    sqlite3_close(db);

    if (g_fail == 0) {
        printf("SQLITE-DEMO: PASS —— 区间表真实落库 %s，重启还原，接缝语义正确\n", path);
        return 0;
    }
    printf("SQLITE-DEMO: %d FAILURE(S)\n", g_fail);
    return g_fail;
}
