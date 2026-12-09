#include "pflog.h"

int pflog_open(pflog_t *l, long pid, long page_size, int nframes, pflog_store_t store) {
    if (l == NULL) return PFLOG_FAIL;
    if (pf_init_ex(&l->pt, page_size, nframes) != PF_OK) return PFLOG_FAIL;
    l->store = store;
    l->pid = pid;
    return PFLOG_OK;
}

void pflog_close(pflog_t *l) {
    if (l == NULL) return;
    pf_destroy(&l->pt);
}

static int append(pflog_t *l, long pfn, int frame, int event) {
    if (l->store.put == NULL) return PFLOG_OK;       /* 没接对象存储时静默跳过 */
    pflog_entry_t e = { l->pid, pfn, frame, event };
    return l->store.put(l->store.ctx, &e) == 1 ? PFLOG_OK : PFLOG_FAIL;
}

int pflog_map(pflog_t *l, long addr) {
    int rc = pf_map(&l->pt, addr);
    if (rc == PF_OK) {
        if (append(l, pf_pfn(&l->pt, addr), pf_frame(&l->pt, addr), PFLOG_MAP) != PFLOG_OK)
            return PFLOG_FAIL;
    }
    /* PF_DUPLICATE 不产生日志对象，压测一天也不会刷出几千条重复日志。 */
    return rc;
}

int pflog_release(pflog_t *l, long addr) {
    long pfn = pf_pfn(&l->pt, addr);
    int frame = pf_frame(&l->pt, addr);
    if (pf_release(&l->pt, addr) != 1) return 0;
    append(l, pfn, frame, PFLOG_RELEASE);
    return 1;
}

int pflog_objects(const pflog_t *l) {
    if (l == NULL || l->store.len == NULL) return 0;
    return l->store.len(l->store.ctx);
}
