#include "wq_pipe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static const char *SCHEMA_SQL =
    "CREATE TABLE IF NOT EXISTS wq_writes ("
    "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  queue TEXT NOT NULL,"
    "  seq INTEGER NOT NULL,"
    "  sec INTEGER NOT NULL,"
    "  len INTEGER NOT NULL,"
    "  tag INTEGER NOT NULL DEFAULT 0,"
    "  batch INTEGER NOT NULL DEFAULT 0,"
    "  landed INTEGER NOT NULL DEFAULT 0,"
    "  group_id INTEGER,"
    "  created_at TEXT NOT NULL DEFAULT (datetime('now')),"
    "  UNIQUE(queue, seq));"
    "CREATE INDEX IF NOT EXISTS idx_wq_writes_queue_landed ON wq_writes(queue, landed);"
    "CREATE TABLE IF NOT EXISTS wq_landed ("
    "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  queue TEXT NOT NULL,"
    "  group_seq INTEGER NOT NULL,"
    "  sec INTEGER NOT NULL,"
    "  len INTEGER NOT NULL,"
    "  writes_merged INTEGER NOT NULL,"
    "  merge_actions INTEGER NOT NULL,"
    "  object_key TEXT NOT NULL UNIQUE,"
    "  created_at TEXT NOT NULL DEFAULT (datetime('now')),"
    "  UNIQUE(queue, group_seq));"
    "CREATE TABLE IF NOT EXISTS wq_queue_state ("
    "  queue TEXT PRIMARY KEY,"
    "  pending INTEGER NOT NULL DEFAULT 0,"
    "  total_writes INTEGER NOT NULL DEFAULT 0,"
    "  total_landed INTEGER NOT NULL DEFAULT 0,"
    "  total_groups INTEGER NOT NULL DEFAULT 0,"
    "  total_merges INTEGER NOT NULL DEFAULT 0,"
    "  updated_at TEXT NOT NULL DEFAULT (datetime('now')));";

void wqp_payload(unsigned long seq, unsigned char out[WQ_PAYLOAD]) {
    for (int i = 0; i < 8; i++)
        out[i] = (unsigned char)((seq >> (8 * i)) & 0xffu);
    for (int j = 0; j < 8; j++)
        out[8 + j] = (unsigned char)(0x5a ^ (int)(seq & 0xff) ^ (j * 0x11));
}

int wqp_open(wq_pipe_t *p, const char *queue,
             const char *db_path, const char *obj_root) {
    if (!p || !queue || !*queue || !db_path || !obj_root) return -1;
    memset(p, 0, sizeof(*p));
    snprintf(p->queue, sizeof(p->queue), "%s", queue);
    wq_init(&p->q);

    if (os_init(&p->os, obj_root) != 0) {
        fprintf(stderr, "wqp: cannot init object store at %s\n", obj_root);
        return -1;
    }
    if (sqlite3_open(db_path, &p->db) != SQLITE_OK) {
        fprintf(stderr, "wqp: sqlite open %s: %s\n", db_path,
                p->db ? sqlite3_errmsg(p->db) : "?");
        if (p->db) sqlite3_close(p->db);
        p->db = NULL;
        return -1;
    }
    sqlite3_busy_timeout(p->db, 5000);
    /* 验收场景按批包事务；NORMAL 在回滚日志模式下显著减少 fsync，
     * 配合显式事务足够保证本组件的崩溃一致性演示。 */
    sqlite3_exec(p->db, "PRAGMA synchronous=NORMAL;", NULL, NULL, NULL);
    char *err = NULL;
    if (sqlite3_exec(p->db, SCHEMA_SQL, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "wqp: schema: %s\n", err ? err : "?");
        sqlite3_free(err);
        sqlite3_close(p->db);
        p->db = NULL;
        return -1;
    }

    /* 初始状态行（计数从 0 开始；重跑同一 db 时由调用方清空或换路径）。 */
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(p->db,
            "INSERT OR IGNORE INTO wq_queue_state(queue) VALUES(?)",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, p->queue, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    return 0;
}

static int state_sync(wq_pipe_t *p) {
    static const char *sql =
        "INSERT INTO wq_queue_state(queue,pending,total_writes,total_landed,"
        "total_groups,total_merges,updated_at) VALUES(?,?,?,?,?,?,datetime('now')) "
        "ON CONFLICT(queue) DO UPDATE SET pending=excluded.pending,"
        "total_writes=excluded.total_writes,total_landed=excluded.total_landed,"
        "total_groups=excluded.total_groups,total_merges=excluded.total_merges,"
        "updated_at=datetime('now')";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(p->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, p->queue, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, p->q.n);
    sqlite3_bind_int64(st, 3, p->total_writes);
    sqlite3_bind_int64(st, 4, p->total_landed);
    sqlite3_bind_int64(st, 5, p->total_groups);
    sqlite3_bind_int64(st, 6, p->total_merges);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : -1;
}

int wqp_write(wq_pipe_t *p, unsigned long sec, int len, unsigned long tag) {
    if (!p || !p->db) return 0;

    /* 队列满先落盘一批，保证 wq_add 不会因为容量静默丢写。 */
    if (p->q.n >= WQ) {
        if (wqp_flush(p) < 0) return 0;
    }

    unsigned long seq = p->seq_next++;
    p->total_writes++;

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(p->db,
            "INSERT INTO wq_writes(queue,seq,sec,len,tag,batch,landed) "
            "VALUES(?,?,?,?,?,?,0)", -1, &st, NULL) != SQLITE_OK) {
        fprintf(stderr, "wqp: prepare wq_writes: %s\n", sqlite3_errmsg(p->db));
        return 0;
    }
    sqlite3_bind_text(st, 1, p->queue, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, (sqlite3_int64)seq);
    sqlite3_bind_int64(st, 3, (sqlite3_int64)sec);
    sqlite3_bind_int(st, 4, len);
    sqlite3_bind_int64(st, 5, (sqlite3_int64)tag);
    sqlite3_bind_int(st, 6, p->batch_id);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        fprintf(stderr, "wqp: insert wq_writes seq=%lu: %s\n", seq, sqlite3_errmsg(p->db));
        return 0;
    }

    if (!wq_add_seq(&p->q, sec, len, seq)) {
        fprintf(stderr, "wqp: wq_add_seq failed at seq=%lu (capacity %d)\n", seq, WQ);
        return 0;
    }
    state_sync(p);
    return 1;
}

int wqp_flush(wq_pipe_t *p) {
    if (!p || !p->db) return -1;
    if (p->q.n == 0) { p->last_merges = 0; p->last_groups = 0; return 0; }

    int n_in = p->q.n;
    int m = wq_merge(&p->q);
    p->last_merges = m;
    p->total_merges += m;

    long parts_sum = 0;
    for (int i = 0; i < p->q.n; i++) parts_sum += p->q.e[i].parts;
    if (parts_sum != n_in || (long)(n_in - p->q.n) != m) {
        fprintf(stderr, "wqp: merge accounting broken: n_in=%d groups=%d merges=%d parts=%ld\n",
                n_in, p->q.n, m, parts_sum);
        return -1;
    }

    p->batch_id++;
    int groups = p->q.n;

    for (int i = 0; i < groups; i++) {
        const wqent_t *e = &p->q.e[i];
        char key[160];
        snprintf(key, sizeof(key), "%s-%lu.obj", p->queue, e->seq);

        size_t plen = (size_t)e->parts * WQ_PAYLOAD;
        unsigned char *buf = malloc(plen ? plen : 1);
        if (!buf) { fprintf(stderr, "wqp: OOM payload\n"); return -1; }
        for (int k = 0; k < e->parts; k++)
            wqp_payload(e->seq + (unsigned long)k, buf + (size_t)k * WQ_PAYLOAD);

        if (os_put(&p->os, WQ_BUCKET, key, buf, plen) != 0) {
            fprintf(stderr, "wqp: object put failed key=%s\n", key);
            free(buf);
            return -1;
        }
        free(buf);

        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(p->db,
                "INSERT INTO wq_landed(queue,group_seq,sec,len,writes_merged,"
                "merge_actions,object_key) VALUES(?,?,?,?,?,?,?)",
                -1, &st, NULL) != SQLITE_OK) {
            fprintf(stderr, "wqp: prepare wq_landed: %s\n", sqlite3_errmsg(p->db));
            return -1;
        }
        sqlite3_bind_text(st, 1, p->queue, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 2, (sqlite3_int64)e->seq);
        sqlite3_bind_int64(st, 3, (sqlite3_int64)e->sec);
        sqlite3_bind_int(st, 4, e->len);
        sqlite3_bind_int(st, 5, e->parts);
        sqlite3_bind_int(st, 6, e->parts - 1);
        sqlite3_bind_text(st, 7, key, -1, SQLITE_TRANSIENT);
        int rc = sqlite3_step(st);
        sqlite3_int64 gid = sqlite3_last_insert_rowid(p->db);
        sqlite3_finalize(st);
        if (rc != SQLITE_DONE) {
            fprintf(stderr, "wqp: insert wq_landed key=%s: %s\n", key, sqlite3_errmsg(p->db));
            return -1;
        }

        /* 回写本组合并的原始写记录（流水线按接收顺序赋 seq，组内 seq 连续）。 */
        sqlite3_stmt *up = NULL;
        if (sqlite3_prepare_v2(p->db,
                "UPDATE wq_writes SET landed=1, group_id=?, batch=? "
                "WHERE queue=? AND seq BETWEEN ? AND ?", -1, &up, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(up, 1, gid);
            sqlite3_bind_int(up, 2, p->batch_id);
            sqlite3_bind_text(up, 3, p->queue, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(up, 4, (sqlite3_int64)e->seq);
            sqlite3_bind_int64(up, 5, (sqlite3_int64)(e->seq + (unsigned long)e->parts - 1));
            sqlite3_step(up);
            sqlite3_finalize(up);
        }

        p->total_landed += e->parts;
        p->total_groups++;
    }

    wq_reset(&p->q);   /* 出队：落盘后队列深度归零，槽位复用 */
    p->last_groups = groups;
    state_sync(p);
    return groups;
}

int wqp_verify_object(const wq_pipe_t *p, const char *key,
                      unsigned long first_seq, int parts) {
    size_t olen = 0;
    int rc = os_get(&p->os, WQ_BUCKET, key, NULL, 0, &olen);
    if (rc != -2 && rc != 0) return -1;
    size_t expect = (size_t)parts * WQ_PAYLOAD;
    if (olen != expect) {
        fprintf(stderr, "verify %s: object len %zu != expected %zu\n", key, olen, expect);
        return -1;
    }
    unsigned char *buf = malloc(olen);
    if (!buf) return -1;
    rc = os_get(&p->os, WQ_BUCKET, key, buf, olen, &olen);
    if (rc != 0) { free(buf); return -1; }
    unsigned char want[WQ_PAYLOAD];
    for (int k = 0; k < parts; k++) {
        wqp_payload(first_seq + (unsigned long)k, want);
        if (memcmp(buf + (size_t)k * WQ_PAYLOAD, want, WQ_PAYLOAD) != 0) {
            fprintf(stderr, "verify %s: payload block %d mismatch (seq=%lu)\n",
                    key, k, first_seq + (unsigned long)k);
            free(buf);
            return -1;
        }
    }
    free(buf);
    return 0;
}

int wqp_begin(wq_pipe_t *p) {
    if (!p || !p->db) return -1;
    char *err = NULL;
    int rc = sqlite3_exec(p->db, "BEGIN;", NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "wqp: BEGIN: %s\n", err ? err : sqlite3_errmsg(p->db));
        sqlite3_free(err);
        return -1;
    }
    return 0;
}

int wqp_commit(wq_pipe_t *p) {
    if (!p || !p->db) return -1;
    char *err = NULL;
    int rc = sqlite3_exec(p->db, "COMMIT;", NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "wqp: COMMIT: %s\n", err ? err : sqlite3_errmsg(p->db));
        sqlite3_free(err);
        return -1;
    }
    return 0;
}

int wqp_rollback(wq_pipe_t *p) {
    if (!p || !p->db) return -1;
    sqlite3_exec(p->db, "ROLLBACK;", NULL, NULL, NULL);
    return 0;
}

void wqp_close(wq_pipe_t *p) {
    if (!p) return;
    if (p->db) sqlite3_close(p->db);
    p->db = NULL;
}
