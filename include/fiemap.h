#ifndef FIEMAP_H
#define FIEMAP_H
#include <stddef.h>

/*
 * 文件区间映射（fiemap）：逻辑字节偏移 -> 所属区间 -> 物理块号。
 *
 * 区间语义是半开区间 [start, start + len)：
 *   - 区间内字节（start .. start+len-1）归本区间；
 *   - 两个相邻区间的接缝字节 off == 后一段的 start（也等于前一段的
 *     start+len）归【后一个】区间，绝不能按闭区间把接缝判给前一段；
 *   - 区间之外（文件头之前、空洞、表尾之后、负偏移）返回 -1（找不到）。
 *
 * 旧实现把区间判成闭区间 [start, start+len] 并顺序扫描，接缝上的偏移
 * 会被先扫到的前一段截走，读路径因而读到前一段的物理块、内容与写入不一致。
 *
 * 规模：区间动态增长，上限只受内存约束（验收到 10,000,000 段）。
 * fm_build 后按 start 升序，fm_lookup64 用 upper_bound 二分，
 * O(log n) 次比较；未 build 时退化为同样正确的半开顺序扫描。
 */

#define FM 16   /* 旧版固定容量宏，保留以兼容旧引用；新版容量动态，不再受此限 */

typedef struct {
    long start;  /* 区间起点（字节偏移，包含） */
    long len;    /* 区间长度（字节，必须 > 0），覆盖 [start, start+len) */
    long phys;   /* 映射到的物理块号（>=0）；找不到的哨兵是 -1 */
} fment_t;

typedef struct {
    fment_t *e;     /* 区间数组；fm_build 后按 start 升序 */
    size_t   n;     /* 已添加区间数 */
    size_t   cap;   /* e 的容量（段数） */
    int      ready; /* 是否已排序建索引 */
} fmt_t;

void fm_init(fmt_t *t);
void fm_destroy(fmt_t *t);

/* 预分配容量（可选，千万级档避免反复 realloc 拷贝）；成功返回 1。 */
int fm_reserve(fmt_t *t, size_t cap);

/* 追加一条区间。start>=0、len>0；成功 1，参数非法或 OOM 返回 0。 */
int fm_add(fmt_t *t, long start, long len, long phys);

/* 排序建索引（已按起点递增追加时跳过排序）；成功返回 1。 */
int fm_build(fmt_t *t);

size_t fm_count(const fmt_t *t);

/* 核心查询：返回偏移所属区间的物理块号；接缝归后段；未命中返回 -1。 */
long fm_lookup64(const fmt_t *t, long off);

/* 旧 API 兼容：返回 int 物理块号，未命中 -1（phys 超出 int 时用 fm_lookup64）。 */
int  fm_lookup(const fmt_t *t, long off);

/* 命中时把所属区间条目拷到 out 并返回 1；未命中返回 0（out 不被改写）。 */
int  fm_find(const fmt_t *t, long off, fment_t *out);

#endif /* FIEMAP_H */
