#include "procview.h"

void pv_init(procview_t *pv) {
    pv->n = 0;
    for (int i = 0; i < PV_MAX_PROCS; i++) { pv->slot[i].pid = 0; pv->slot[i].pt = NULL; }
}

int pv_register(procview_t *pv, long pid, pft_t *pt) {
    if (pv->n >= PV_MAX_PROCS) return -1;
    for (int i = 0; i < pv->n; i++) if (pv->slot[i].pid == pid) return -1;
    pv->slot[pv->n].pid = pid;
    pv->slot[pv->n].pt = pt;
    pv->n++;
    return 0;
}

pft_t *pv_find(procview_t *pv, long pid) {
    for (int i = 0; i < pv->n; i++) if (pv->slot[i].pid == pid) return pv->slot[i].pt;
    return NULL;
}

int pv_mapped_pages(const procview_t *pv, long pid) {
    for (int i = 0; i < pv->n; i++)
        if (pv->slot[i].pid == pid) return pf_mapped_count(pv->slot[i].pt);
    return -1;
}

int pv_frames_used(const procview_t *pv, long pid) {
    for (int i = 0; i < pv->n; i++)
        if (pv->slot[i].pid == pid) return pf_mapped_count(pv->slot[i].pt);
    return -1;
}

int pv_proc_count(const procview_t *pv) { return pv->n; }
