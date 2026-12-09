/* wq_pipe：写盘队列流水线的命令行入口，也是服务端写入路径的同一套引擎。
 *
 *   wq_pipe stress-same <N> <db> <objroot> [sector]
 *       同一扇区连续写 N 次（题面丢写压测的加强版，每条带唯一 seq 负载），
 *       校验落盘组数 == N、DB 队列表行数 == N、对象数 == N、
 *       每个对象的负载按 seq 逐块读回匹配。
 *
 *   wq_pipe adj-chain <N> <db> <objroot> [base_sector]
 *       N 条首尾相邻的扇区写，校验合并后长度总量 == N、
 *       合并动作数 == N - 组数、每个合并对象的全部原始负载可读回。
 *
 * 退出码 0 表示该场景全部核对通过。
 */
#include "wq_pipe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int sql_int64(wq_pipe_t *p, const char *sql, long long *out) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(p->db, sql, -1, &st, NULL) != SQLITE_OK) {
        fprintf(stderr, "SQL prepare failed: %s\n", sqlite3_errmsg(p->db));
        return -1;
    }
    int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) *out = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return rc == SQLITE_ROW ? 0 : -1;
}

/* 遍历 wq_landed，逐对象读回校验负载；返回校验的对象数，-1 出错。 */
static int verify_landed_objects(wq_pipe_t *p) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(p->db,
            "SELECT group_seq, writes_merged, object_key FROM wq_landed "
            "WHERE queue=? ORDER BY id", -1, &st, NULL) != SQLITE_OK) {
        fprintf(stderr, "prepare landed scan: %s\n", sqlite3_errmsg(p->db));
        return -1;
    }
    sqlite3_bind_text(st, 1, p->queue, -1, SQLITE_TRANSIENT);
    int verified = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        unsigned long first_seq = (unsigned long)sqlite3_column_int64(st, 0);
        int parts = sqlite3_column_int(st, 1);
        const unsigned char *key = sqlite3_column_text(st, 2);
        if (wqp_verify_object(p, (const char *)key, first_seq, parts) != 0) {
            sqlite3_finalize(st);
            return -1;
        }
        verified++;
    }
    sqlite3_finalize(st);
    return verified;
}

static int run_stress_same(int n, const char *db_path, const char *obj_root,
                           unsigned long sector) {
    wq_pipe_t p;
    if (wqp_open(&p, "qsame", db_path, obj_root) != 0) return 1;
    printf("stress-same: N=%d sector=%lu WQ=%d db=%s obj=%s\n",
           n, sector, WQ, db_path, obj_root);

    if (wqp_begin(&p) != 0) { wqp_close(&p); return 1; }
    for (int i = 0; i < n; i++) {
        if (!wqp_write(&p, sector, 1, (unsigned long)i)) {
            fprintf(stderr, "write %d failed\n", i);
            wqp_rollback(&p);
            wqp_close(&p);
            return 1;
        }
    }
    if (wqp_flush(&p) < 0) { wqp_rollback(&p); wqp_close(&p); return 1; }
    if (wqp_commit(&p) != 0) { wqp_close(&p); return 1; }

    long long writes_rows = 0, landed_rows = 0;
    long long groups = 0, parts_sum = 0, actions_sum = 0, len_sum = 0;
    int ok = 1;
    if (sql_int64(&p, "SELECT COUNT(*) FROM wq_writes WHERE queue='qsame'", &writes_rows) != 0) ok = 0;
    if (sql_int64(&p, "SELECT SUM(landed) FROM wq_writes WHERE queue='qsame'", &landed_rows) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COUNT(*) FROM wq_landed WHERE queue='qsame'", &groups) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COALESCE(SUM(writes_merged),0) FROM wq_landed WHERE queue='qsame'", &parts_sum) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COALESCE(SUM(merge_actions),0) FROM wq_landed WHERE queue='qsame'", &actions_sum) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COALESCE(SUM(len),0) FROM wq_landed WHERE queue='qsame'", &len_sum) != 0) ok = 0;

    int verified = verify_landed_objects(&p);
    long objects = os_count(&p.os, WQ_BUCKET);

    int checks_ok = ok && writes_rows == n && landed_rows == n && groups == n &&
                    parts_sum == n && actions_sum == 0 && len_sum == n &&
                    verified == n && objects == n;
    printf("WQ_PIPE_RESULT {\"scenario\":\"stress-same\",\"writes\":%d,"
           "\"writes_rows\":%lld,\"landed_rows\":%lld,\"groups\":%lld,"
           "\"parts_sum\":%lld,\"merge_actions\":%lld,\"len_sum\":%lld,"
           "\"objects\":%ld,\"payload_verified\":%d,\"ok\":%s}\n",
           n, writes_rows, landed_rows, groups, parts_sum, actions_sum, len_sum,
           objects, verified, checks_ok ? "true" : "false");
    wqp_close(&p);
    return checks_ok ? 0 : 1;
}

static int run_adj_chain(int n, const char *db_path, const char *obj_root,
                         unsigned long base) {
    wq_pipe_t p;
    if (wqp_open(&p, "qchain", db_path, obj_root) != 0) return 1;
    printf("adj-chain: N=%d base=%lu WQ=%d db=%s obj=%s\n",
           n, base, WQ, db_path, obj_root);

    if (wqp_begin(&p) != 0) { wqp_close(&p); return 1; }
    for (int i = 0; i < n; i++) {
        if (!wqp_write(&p, base + (unsigned long)i, 1, (unsigned long)i)) {
            fprintf(stderr, "write %d failed\n", i);
            wqp_rollback(&p);
            wqp_close(&p);
            return 1;
        }
    }
    if (wqp_flush(&p) < 0) { wqp_rollback(&p); wqp_close(&p); return 1; }
    if (wqp_commit(&p) != 0) { wqp_close(&p); return 1; }

    long long writes_rows = 0, landed_rows = 0, groups = 0;
    long long parts_sum = 0, actions_sum = 0, len_sum = 0;
    int ok = 1;
    if (sql_int64(&p, "SELECT COUNT(*) FROM wq_writes WHERE queue='qchain'", &writes_rows) != 0) ok = 0;
    if (sql_int64(&p, "SELECT SUM(landed) FROM wq_writes WHERE queue='qchain'", &landed_rows) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COUNT(*) FROM wq_landed WHERE queue='qchain'", &groups) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COALESCE(SUM(writes_merged),0) FROM wq_landed WHERE queue='qchain'", &parts_sum) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COALESCE(SUM(merge_actions),0) FROM wq_landed WHERE queue='qchain'", &actions_sum) != 0) ok = 0;
    if (sql_int64(&p, "SELECT COALESCE(SUM(len),0) FROM wq_landed WHERE queue='qchain'", &len_sum) != 0) ok = 0;

    int verified = verify_landed_objects(&p);
    long objects = os_count(&p.os, WQ_BUCKET);

    /* 合并动作数必须恰好等于“原始写条数 - 存活组数”，且对象数 == 组数。 */
    int checks_ok = ok && writes_rows == n && landed_rows == n &&
                    parts_sum == n && len_sum == n &&
                    actions_sum == (long long)n - groups &&
                    verified == (int)groups && objects == groups;
    printf("WQ_PIPE_RESULT {\"scenario\":\"adj-chain\",\"writes\":%d,"
           "\"writes_rows\":%lld,\"landed_rows\":%lld,\"groups\":%lld,"
           "\"parts_sum\":%lld,\"merge_actions\":%lld,\"len_sum\":%lld,"
           "\"objects\":%ld,\"payload_objects_verified\":%d,\"ok\":%s}\n",
           n, writes_rows, landed_rows, groups, parts_sum, actions_sum, len_sum,
           objects, verified, checks_ok ? "true" : "false");
    wqp_close(&p);
    return checks_ok ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr,
                "usage:\n"
                "  %s stress-same <N> <db> <objroot> [sector]\n"
                "  %s adj-chain  <N> <db> <objroot> [base_sector]\n",
                argv[0], argv[0]);
        return 2;
    }
    const char *cmd = argv[1];
    int n = atoi(argv[2]);
    const char *db = argv[3];
    const char *root = argv[4];
    unsigned long arg5 = argc >= 6 ? strtoul(argv[5], NULL, 10) : 0;
    if (n <= 0) { fprintf(stderr, "N must be positive\n"); return 2; }

    if (strcmp(cmd, "stress-same") == 0)
        return run_stress_same(n, db, root, argc >= 6 ? arg5 : 777UL);
    if (strcmp(cmd, "adj-chain") == 0)
        return run_adj_chain(n, db, root, argc >= 6 ? arg5 : 1000000UL);

    fprintf(stderr, "unknown subcommand: %s\n", cmd);
    return 2;
}
