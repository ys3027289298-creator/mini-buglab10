/* dentdb.c —— 目录缓存表 SQLite 持久化实现。 */
#define _POSIX_C_SOURCE 200809L
#include "dentdb.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct dentdb {
    sqlite3 *conn;
};

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

int dentdb_open(dentdb_t **out, const char *db_path) {
    if (out == NULL || db_path == NULL) return -1;
    *out = NULL;

    dentdb_t *db = calloc(1, sizeof(*db));
    if (db == NULL) return -1;

    int rc = sqlite3_open_v2(db_path, &db->conn,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "dentdb: open %s: %s\n", db_path,
                db->conn ? sqlite3_errmsg(db->conn) : "?");
        if (db->conn) sqlite3_close(db->conn);
        free(db);
        return -1;
    }
    sqlite3_busy_timeout(db->conn, 5000);
    sqlite3_exec(db->conn, "PRAGMA journal_mode=WAL;", NULL, NULL, NULL);
    sqlite3_exec(db->conn, "PRAGMA synchronous=NORMAL;", NULL, NULL, NULL);

    const char *schema =
        "CREATE TABLE IF NOT EXISTS directory_cache ("
        "  name       TEXT    NOT NULL PRIMARY KEY"
        "               CHECK(length(name) BETWEEN 1 AND 64),"
        "  ino        INTEGER NOT NULL,"
        "  hit_count  INTEGER NOT NULL DEFAULT 0 CHECK(hit_count >= 0),"
        "  created_ms INTEGER NOT NULL,"
        "  updated_ms INTEGER NOT NULL);"
        "CREATE INDEX IF NOT EXISTS idx_directory_cache_ino"
        "  ON directory_cache(ino);"
        "CREATE INDEX IF NOT EXISTS idx_directory_cache_hits"
        "  ON directory_cache(hit_count DESC);";
    char *err = NULL;
    if (sqlite3_exec(db->conn, schema, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "dentdb: schema: %s\n", err ? err : "?");
        sqlite3_free(err);
        sqlite3_close(db->conn);
        free(db);
        return -1;
    }

    *out = db;
    return 0;
}

void dentdb_close(dentdb_t *db) {
    if (db == NULL) return;
    if (db->conn) sqlite3_close(db->conn);
    free(db);
}

int dentdb_upsert(dentdb_t *db, const char *name, int ino, long long now) {
    if (db == NULL || name == NULL || name[0] == '\0') return -1;
    if (strlen(name) > DENTDB_NAME_MAX) return -1;

    /* INSERT OR IGNORE：同名已存在时保留首次的 ino/hit_count，
     * 与 dn_add 的幂等语义一致（同一个名字加两次还是同一个号）。 */
    const char *sql =
        "INSERT OR IGNORE INTO directory_cache"
        "(name, ino, hit_count, created_ms, updated_ms)"
        " VALUES(?1, ?2, 0, ?3, ?3);";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) != SQLITE_OK) {
        fprintf(stderr, "dentdb: prepare upsert: %s\n", sqlite3_errmsg(db->conn));
        return -1;
    }
    sqlite3_bind_text(st, 1, name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, ino);
    sqlite3_bind_int64(st, 3, now > 0 ? now : now_ms());

    int rc = sqlite3_step(st);
    int inserted = (rc == SQLITE_DONE) ? sqlite3_changes(db->conn) : -1;
    if (rc != SQLITE_DONE)
        fprintf(stderr, "dentdb: upsert step: %s\n", sqlite3_errmsg(db->conn));
    sqlite3_finalize(st);
    return inserted >= 0 ? inserted : -1;
}

int dentdb_record_hit(dentdb_t *db, const char *name, long long now) {
    if (db == NULL || name == NULL) return -1;
    const char *sql =
        "UPDATE directory_cache SET hit_count = hit_count + 1,"
        " updated_ms = ?2 WHERE name = ?1;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, now > 0 ? now : now_ms());
    int rc = sqlite3_step(st);
    int changed = (rc == SQLITE_DONE) ? sqlite3_changes(db->conn) : 0;
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE && changed == 1) ? 0 : -1;
}

int dentdb_get_hit(const dentdb_t *db, const char *name, uint64_t *hit_out) {
    if (db == NULL || name == NULL || hit_out == NULL) return -1;
    const char *sql = "SELECT hit_count FROM directory_cache WHERE name = ?1;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, name, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    int found = 0;
    if (rc == SQLITE_ROW) {
        *hit_out = (uint64_t)sqlite3_column_int64(st, 0);
        found = 1;
    }
    sqlite3_finalize(st);
    return found ? 0 : -1;
}

int dentdb_list(const dentdb_t *db, dentdb_row_t *rows, int cap) {
    if (db == NULL || rows == NULL || cap <= 0) return -1;
    const char *sql =
        "SELECT name, ino, hit_count FROM directory_cache ORDER BY name;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) != SQLITE_OK) return -1;

    int n = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (n < cap) {
            const unsigned char *nm = sqlite3_column_text(st, 0);
            size_t len = (size_t)sqlite3_column_bytes(st, 0);
            if (len > DENTDB_NAME_MAX) len = DENTDB_NAME_MAX;
            memcpy(rows[n].name, nm, len);
            rows[n].name[len] = '\0';
            rows[n].ino = sqlite3_column_int(st, 1);
            rows[n].hit_count = (uint64_t)sqlite3_column_int64(st, 2);
        }
        ++n;
    }
    sqlite3_finalize(st);
    return n; /* n > cap 时调用方可知被截断（本任务规模不会发生） */
}

int dentdb_count(const dentdb_t *db) {
    if (db == NULL) return -1;
    const char *sql = "SELECT COUNT(*) FROM directory_cache;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    int rc = sqlite3_step(st);
    int n = (rc == SQLITE_ROW) ? sqlite3_column_int(st, 0) : -1;
    sqlite3_finalize(st);
    return n;
}
