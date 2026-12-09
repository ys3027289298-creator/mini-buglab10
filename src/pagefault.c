#include "pagefault.h"
#include <stdlib.h>

#define EMPTY_PFN LONG_MIN

/* splitmix64：把页号打散，避免顺序页号在哈希表里聚成一簇。 */
static unsigned long long hash_pfn(long pfn) {
    unsigned long long x = (unsigned long long)pfn + 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static int is_pow2(long v) { return v > 0 && (v & (v - 1)) == 0; }

int pf_init_ex(pft_t *t, long page_size, int nframes) {
    if (t == NULL) return PF_BADARG;
    if (!is_pow2(page_size) || page_size < PF_MIN_PAGE || page_size > PF_MAX_PAGE)
        return PF_BADARG;
    if (nframes <= 0 || nframes > PF_MAX_FRAMES) return PF_BADARG;

    /* 槽数取 >= 2*nframes 的最小 2 次幂，保证负载因子不超过 0.5，探测路径短。 */
    long cap = 1;
    while (cap < 2L * nframes) cap <<= 1;

    int shift = 0;
    for (long p = page_size; p > 1; p >>= 1) shift++;

    t->e = (pfg_t *)malloc((size_t)cap * sizeof(pfg_t));
    if (t->e == NULL) return PF_BADARG;
    for (long i = 0; i < cap; i++) { t->e[i].pfn = EMPTY_PFN; t->e[i].frame = -1; }

    t->mask = cap - 1;
    t->page_size = page_size;
    t->shift = shift;
    t->nframes = nframes;
    t->mapped = 0;
    return PF_OK;
}

void pf_init(pft_t *t) { pf_init_ex(t, PF_4K, PF_DEFAULT_FRAMES); }

void pf_destroy(pft_t *t) {
    if (t == NULL) return;
    free(t->e);
    t->e = NULL;
    t->mask = 0;
    t->shift = 0;
    t->mapped = t->nframes = 0;
}

long pf_pfn(const pft_t *t, long addr) {
    /*
     * 页大小是 2 的幂。算术右移 + 回补完成向负无穷取整（floor），
     * 对正负地址都成立：-1 与 0..4095 落在不同页，不会和地址 0 撞页。
     */
    return (addr >> t->shift) + ((addr & (t->page_size - 1)) < 0 ? 1 : 0);
}

/* 找页号所在槽：命中返回槽下标，未命中返回可插入的空槽。 */
static long locate(const pft_t *t, long pfn) {
    long i = (long)(hash_pfn(pfn) & (unsigned long long)t->mask);
    for (;;) {
        if (t->e[i].pfn == EMPTY_PFN || t->e[i].pfn == pfn) return i;
        i = (i + 1) & t->mask;
    }
}

int pf_map(pft_t *t, long addr) {
    if (t == NULL || t->e == NULL) return PF_BADARG;
    long pfn = pf_pfn(t, addr);
    long i = locate(t, pfn);
    if (t->e[i].pfn == pfn) return PF_DUPLICATE;       /* 同一页只映射一次 */
    if (t->mapped >= t->nframes) return PF_FULL;       /* 映射页数不超过物理框数 */
    t->e[i].pfn = pfn;
    t->e[i].frame = t->mapped;                         /* 框号即当前已分配数 */
    t->mapped++;
    return PF_OK;
}

int pf_present(const pft_t *t, long addr) {
    if (t == NULL || t->e == NULL) return 0;
    long pfn = pf_pfn(t, addr);
    long i = locate(t, pfn);
    return t->e[i].pfn == pfn;
}

int pf_frame(const pft_t *t, long addr) {
    if (t == NULL || t->e == NULL) return -1;
    long pfn = pf_pfn(t, addr);
    long i = locate(t, pfn);
    return t->e[i].pfn == pfn ? t->e[i].frame : -1;
}

int pf_release(pft_t *t, long addr) {
    if (t == NULL || t->e == NULL) return 0;
    long pfn = pf_pfn(t, addr);
    long i = locate(t, pfn);
    if (t->e[i].pfn != pfn) return 0;

    /* 删除后向后重排，避免在探测路径上留下“墓碑”洞。 */
    long j = i;
    for (;;) {
        j = (j + 1) & t->mask;
        if (t->e[j].pfn == EMPTY_PFN) break;
        long k = (long)(hash_pfn(t->e[j].pfn) & (unsigned long long)t->mask);
        /* 若 j 的本籍槽不在 (i, j] 这段绕行区间里，就要搬回 i。 */
        if ((j > i && (k <= i || k > j)) || (j < i && (k <= i && k > j))) {
            t->e[i] = t->e[j];
            i = j;
        }
    }
    t->e[i].pfn = EMPTY_PFN;
    t->e[i].frame = -1;
    t->mapped--;
    return 1;
}

int pf_restore(pft_t *t, long pfn, int frame) {
    if (t == NULL || t->e == NULL) return PF_BADARG;
    if (frame < 0 || frame >= t->nframes) return PF_BADARG;
    long i = locate(t, pfn);
    if (t->e[i].pfn == pfn) return PF_DUPLICATE;       /* 库内重复记录也不重复占槽 */
    if (t->mapped >= t->nframes) return PF_FULL;
    t->e[i].pfn = pfn;
    t->e[i].frame = frame;                             /* 沿用数据库里的框号，不重新分配 */
    t->mapped++;
    return PF_OK;
}

int pf_mapped_count(const pft_t *t) { return t ? t->mapped : 0; }
int pf_frames_free(const pft_t *t) { return t ? t->nframes - t->mapped : 0; }
