#ifndef PAGEFAULT_H
#define PAGEFAULT_H
#include <stddef.h>
#include <limits.h>

/*
 * 页错误：缺页时按“页号”映射，而不是按原始地址。
 * 同一页里的任意地址只占一条映射、一个物理框；不同页各占一个。
 * 页大小可在初始化时配置（4K..64M，必须是 2 的幂）。
 */

#define PF_4K   (4L * 1024)
#define PF_8K   (8L * 1024)
#define PF_64K  (64L * 1024)
#define PF_1M   (1024L * 1024)
#define PF_4M   (4L * 1024 * 1024)
#define PF_16M  (16L * 1024 * 1024)
#define PF_64M  (64L * 1024 * 1024)
#define PF_MIN_PAGE PF_4K
#define PF_MAX_PAGE PF_64M

#define PF_DEFAULT_FRAMES 16384   /* 压测规模：一万页 */
#define PF_MAX_FRAMES     (1 << 24)

/* pf_map / pf_restore 返回值 */
#define PF_OK        1   /* 新建立了一条映射 */
#define PF_DUPLICATE 0   /* 页已映射，去重命中，未再占框 */
#define PF_FULL     -1   /* 物理框已用完 */
#define PF_BADARG   -2   /* 参数非法（页大小不是 2 的幂等） */

typedef struct {
    long pfn;     /* 页号 = addr / page_size，EMPTY 表示空槽 */
    int  frame;   /* 分配到的物理框号 */
} pfg_t;

typedef struct {
    pfg_t *e;       /* 开址寻址哈希槽，容量 = 2 * nframes（负载 <= 0.5） */
    long   mask;    /* 槽数 - 1，槽数是 2 的幂 */
    long   page_size;
    int    shift;   /* page_size = 1 << shift，pfn 计算直接移位，避免热路径循环 */
    int    nframes; /* 物理框上限 */
    int    mapped;  /* 已映射页数 = 已占用物理框数 */
} pft_t;

/* 注：页号 LONG_MIN 保留为哈希空槽哨兵，不在可映射地址范围内。 */

void pf_init(pft_t *t);                                  /* 默认 4K 页、默认框数 */
int  pf_init_ex(pft_t *t, long page_size, int nframes);  /* 自定义页大小/框数 */
void pf_destroy(pft_t *t);

/* 缺页映射：同一页重复调用返回 PF_DUPLICATE 且不重复占框。 */
int  pf_map(pft_t *t, long addr);

/* 页内任意地址是否已可读（按页号判断，不按原始地址）。 */
int  pf_present(const pft_t *t, long addr);

/* 该地址所在页对应的物理框号，未映射返回 -1。 */
int  pf_frame(const pft_t *t, long addr);

/* 回收一页的物理框；未映射返回 0。 */
int  pf_release(pft_t *t, long addr);

/* 从数据库里已持久化的 (页号, 框号) 记录重建映射，不重新分配框。 */
int  pf_restore(pft_t *t, long pfn, int frame);

long pf_pfn(const pft_t *t, long addr);   /* 地址 -> 页号 */
int  pf_mapped_count(const pft_t *t);     /* 已映射页数 */
int  pf_frames_free(const pft_t *t);      /* 剩余物理框 */
#endif
