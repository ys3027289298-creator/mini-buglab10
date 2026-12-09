#ifndef PFDB_H
#define PFDB_H
#include "pagefault.h"

/*
 * 映射表落数据库的页表。
 * 数据库通过后端接口注入（put/get 一条记录、统计条数），
 * 生产环境接真实数据库驱动，测试用内存后端。
 * 每条 (pid, 页号) 只存一次，和页表去重保持一致。
 */

#define PFDB_OK        1
#define PFDB_DUPLICATE 0
#define PFDB_FAIL     -1

typedef struct {
    long pid;
    long pfn;
    int  frame;
} pfdb_row_t;

typedef struct {
    int  (*put)(void *ctx, const pfdb_row_t *row);    /* 已存在应返回 0，新增返回 1 */
    int  (*count)(void *ctx, long pid);               /* 该进程已持久化的页数 */
    int  (*get_at)(void *ctx, long pid, int idx, pfdb_row_t *out); /* 第 idx 条 */
    void *ctx;
} pfdb_backend_t;

typedef struct {
    pft_t           pt;
    pfdb_backend_t  db;
    long            pid;
} pfdb_t;

int  pfdb_open(pfdb_t *m, long pid, long page_size, int nframes, pfdb_backend_t db);
void pfdb_close(pfdb_t *m);

/* 缺页映射并把新映射写进数据库；重复页不落库。返回 PF_*。 */
int  pfdb_map(pfdb_t *m, long addr);

/* 从数据库把该进程的页表记录全部装回内存页表。 */
int  pfdb_load(pfdb_t *m);

int  pfdb_db_rows(const pfdb_t *m);     /* 数据库里的映射条数 */
int  pfdb_mapped(const pfdb_t *m);      /* 内存里的映射页数 */
#endif
