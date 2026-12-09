#include "fiemap.h"
#include <stdlib.h>

void fm_init(fmt_t *t) {
    if (t == NULL) return;
    t->e = NULL;
    t->n = 0;
    t->cap = 0;
    t->ready = 0;
}

void fm_destroy(fmt_t *t) {
    if (t == NULL) return;
    free(t->e);
    t->e = NULL;
    t->n = 0;
    t->cap = 0;
    t->ready = 0;
}

int fm_reserve(fmt_t *t, size_t cap) {
    if (t == NULL) return 0;
    if (cap <= t->cap) return 1;
    fment_t *p = (fment_t *)realloc(t->e, cap * sizeof(fment_t));
    if (p == NULL) return 0;
    t->e = p;
    t->cap = cap;
    return 1;
}

int fm_add(fmt_t *t, long start, long len, long phys) {
    if (t == NULL || start < 0 || len <= 0) return 0;
    if (t->n == t->cap) {
        size_t nc = t->cap == 0 ? FM : t->cap * 2;
        if (nc < t->n + 1) nc = t->n + 1; /* 容量溢出保护 */
        if (!fm_reserve(t, nc)) return 0;
    }
    t->e[t->n].start = start;
    t->e[t->n].len = len;
    t->e[t->n].phys = phys;
    t->n++;
    t->ready = 0; /* 新增后索引失效，下次查询走正确的顺序回退或等待 fm_build */
    return 1;
}

static int fm_cmp_start(const void *a, const void *b) {
    long sa = ((const fment_t *)a)->start;
    long sb = ((const fment_t *)b)->start;
    if (sa < sb) return -1;
    if (sa > sb) return 1;
    return 0;
}

int fm_build(fmt_t *t) {
    if (t == NULL) return 0;
    if (t->n == 0) { t->ready = 1; return 1; }

    /* 文件区间表通常按起点顺序追加（落库再按 seq 载入也是有序的），
     * 严格递增时无需 qsort，千万档下省掉 O(n log n) 排序。 */
    int ascending = 1;
    for (size_t i = 1; i < t->n; i++) {
        if (t->e[i].start <= t->e[i - 1].start) { ascending = 0; break; }
    }
    if (!ascending) qsort(t->e, t->n, sizeof(fment_t), fm_cmp_start);
    t->ready = 1;
    return 1;
}

size_t fm_count(const fmt_t *t) { return t == NULL ? 0 : t->n; }

/*
 * 定位偏移所属区间，命中返回 1 并把下标写入 *idx。
 *
 * 有序路径取“最后一个 start <= off”的区间（upper_bound 减一）：
 * 接缝 off == 后一段 start 时，选中的正是后一段，这是接缝归属的关键。
 * 随后用 off - start < len 做半开包含判定；不满足说明落在该段右端点
 * 之外（相邻段之间的空洞、或整表尾部之后），返回未命中。
 * 用减法而非 start + len，避免长偏移下的有符号溢出。
 */
static int fm_locate(const fmt_t *t, long off, size_t *idx) {
    if (t == NULL || t->n == 0 || off < 0) return 0;

    if (!t->ready) {
        /* 未 build 的回退路径：与修复后完全相同的半开判定，按添加顺序
         * 返回第一个包含 off 的区间；接缝处前一段因 off < start+len 为假
         * 而被跳过，自然落到后一段。 */
        for (size_t i = 0; i < t->n; i++) {
            const fment_t *p = &t->e[i];
            if (off >= p->start && off - p->start < p->len) {
                *idx = i;
                return 1;
            }
        }
        return 0;
    }

    const fment_t *e = t->e;
    size_t lo = 0, hi = t->n;
    /*
     * 无分支 upper_bound：随机偏移下二分每一步的比较结果近似随机，
     * 分支版本会有大量预测失败（每步约十几周期）。这里用条件选择让
     * 编译器生成 cmov，热路径（30ns 预算）更稳；语义仍是
     * “最后一个 start <= off 的位置 +1”。
     */
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int le = (e[mid].start <= off);
        lo = le ? mid + 1 : lo;
        hi = le ? hi : mid;
    }
    if (lo == 0) return 0; /* off 小于所有区间起点（文件头之前） */

    size_t i = lo - 1;
    const fment_t *p = &e[i];
    if (off - p->start >= p->len) return 0; /* 空洞 / 表尾之后 */
    *idx = i;
    return 1;
}

long fm_lookup64(const fmt_t *t, long off) {
    size_t i;
    if (!fm_locate(t, off, &i)) return -1;
    return t->e[i].phys;
}

int fm_lookup(const fmt_t *t, long off) {
    long phys = fm_lookup64(t, off);
    if (phys < 0) return -1;
    return (int)phys;
}

int fm_find(const fmt_t *t, long off, fment_t *out) {
    size_t i;
    if (!fm_locate(t, off, &i)) return 0;
    if (out != NULL) *out = t->e[i];
    return 1;
}
