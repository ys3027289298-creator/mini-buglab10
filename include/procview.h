#ifndef PROCVIEW_H
#define PROCVIEW_H
#include "pagefault.h"

/*
 * 前端按接口展示每个进程映射了多少页。
 * 注册表持有各进程的页表，按 pid 查映射页数/物理框用量。
 */

#define PV_MAX_PROCS 64

typedef struct {
    long  pid;
    pft_t *pt;
} pv_slot_t;

typedef struct {
    pv_slot_t slot[PV_MAX_PROCS];
    int       n;
} procview_t;

void pv_init(procview_t *pv);
int  pv_register(procview_t *pv, long pid, pft_t *pt);  /* 0=成功 -1=满/重复 */
pft_t *pv_find(procview_t *pv, long pid);
int  pv_mapped_pages(const procview_t *pv, long pid);   /* 该进程映射页数，未知返回 -1 */
int  pv_frames_used(const procview_t *pv, long pid);
int  pv_proc_count(const procview_t *pv);
#endif
