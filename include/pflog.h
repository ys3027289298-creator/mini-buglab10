#ifndef PFLOG_H
#define PFLOG_H
#include "pagefault.h"

/*
 * 映射日志进对象存储。
 * 对象存储以后端接口注入（生产接 S3 等，测试用内存实现）。
 * 只有真正新建的映射才记日志：同一页重复缺页只去重，不重复写日志。
 */

#define PFLOG_OK    1
#define PFLOG_FAIL -1

typedef struct {
    long pid;
    long pfn;
    int  frame;
    int  event;      /* PFLOG_MAP 或 PFLOG_RELEASE */
} pflog_entry_t;

#define PFLOG_MAP     1
#define PFLOG_RELEASE 2

typedef struct {
    int  (*put)(void *ctx, const pflog_entry_t *e);  /* 追加一条对象 */
    int  (*len)(void *ctx);                           /* 已写对象条数 */
    void *ctx;
} pflog_store_t;

typedef struct {
    pft_t        pt;
    pflog_store_t store;
    long          pid;
} pflog_t;

int  pflog_open(pflog_t *l, long pid, long page_size, int nframes, pflog_store_t store);
void pflog_close(pflog_t *l);

int  pflog_map(pflog_t *l, long addr);      /* 新建映射才追加日志 */
int  pflog_release(pflog_t *l, long addr);  /* 回收追加一条 RELEASE */
int  pflog_objects(const pflog_t *l);
#endif
