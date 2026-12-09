#ifndef FMDB_H
#define FMDB_H
#include "fiemap.h"

/*
 * 区间表落数据库的“区间表”层。
 *
 * 生产环境把每个文件的区间行 (file_id, seq, start_off, len_bytes,
 * phys_block) 写进数据库的 fm_interval 表；数据库驱动通过后端接口注入
 * （put 一行 / 统计某文件行数 / 按 seq 取第 idx 行），核心逻辑不绑定
 * 具体驱动。测试用 tests/fm_memdb.h 的内存后端，tools/fm_sqlite_demo.c
 * 提供真实 SQLite 后端与建表/载入验证。
 *
 * 写入与内存映射保持一致：fmdb_add 同时追加内存区间和数据库行，
 * 重启后 fmdb_load 按行重建映射，接缝语义由 fiemap 核心保证。
 */

#define FMDB_OK   1
#define FMDB_DUP  0
#define FMDB_FAIL -1

typedef struct {
    long file_id;
    long seq;       /* 文件内区间序号，从 0 递增 */
    long start;     /* 区间起点字节偏移 */
    long len;       /* 区间长度 */
    long phys;      /* 物理块号 */
} fmdb_row_t;

typedef struct {
    int (*put)(void *ctx, const fmdb_row_t *row);              /* 新增返回 1，重复返回 0，错误 -1 */
    int (*count)(void *ctx, long file_id);                     /* 该文件持久化的区间行数 */
    int (*get_at)(void *ctx, long file_id, int idx, fmdb_row_t *out); /* 按 seq 顺序取第 idx 行 */
    void *ctx;
} fmdb_backend_t;

typedef struct {
    fmt_t           map;
    fmdb_backend_t  db;
    long            file_id;
    long            seq;
} fmdb_t;

/* 打开一个文件的区间表句柄（db 三个回调必须非空）。 */
int  fmdb_open(fmdb_t *m, long file_id, fmdb_backend_t db);
void fmdb_close(fmdb_t *m);

/* 追加一条区间：进内存映射并写一行数据库；后端失败返回 FMDB_FAIL。 */
int  fmdb_add(fmdb_t *m, long start, long len, long phys);

/* 排序建索引（所有 add 完成后调用；load 内部已调用）。 */
int  fmdb_build(fmdb_t *m);

/* 从数据库把该文件的区间行全部装回内存映射。 */
int  fmdb_load(fmdb_t *m);

long         fmdb_count(const fmdb_t *m);   /* 内存区间数 */
const fmt_t *fmdb_map(const fmdb_t *m);

#endif /* FMDB_H */
