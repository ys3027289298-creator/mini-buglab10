#ifndef SEGMERGE_H
#define SEGMERGE_H

/*
 * 段合并（存储链路 · segmerge）
 *
 * 段一律用半开区间表示：覆盖字节范围 [start, start + len)，
 * start 含、终点 end = start + len 不含。
 *
 * 两条段满足下列任一关系时必须合并成一条：
 *   1. 首尾相接：a.end == b.start（两段间隔为 0，例如 [0,100) 与 [100,200)）；
 *   2. 相互重叠：区间有公共字节（同起点、部分重叠、包含都算）。
 * 两段之间存在正间隔（b.start > a.end）时不合并。
 *
 * 合并结果为 [min(start), max(end))，长度恒等于
 *   len_a + len_b - overlap
 * 其中 overlap = max(0, min(end_a,end_b) - max(start_a,start_b))；
 * 首尾相接时 overlap = 0。
 *
 * sgt_t 对应服务端数据库的段表：sg_add 写入一行，sg_merge 是后台
 * 合并任务的一次全量归并。归并后规范段按起点升序紧凑在 e[0..k)，
 * 这些行 used=1；被吸收的历史行 used=0。前端按卷显示段数读
 * sg_count()（等价于段表里有效行计数），段信息可直接序列化 e[0..k)
 * 进对象存储。
 */

/* 内联段表容量：验收要求段数 2..10000 逐档，16384 留足余量。
 * 单表约 393KB，可直接在栈上分配。 */
#define SG 16384

typedef struct {
    long start;  /* 区间起点（含），卷内字节偏移 */
    long len;   /* 区间长度（>0）；终点 end = start + len（不含） */
    int  used;  /* 1=段表有效行；0=已被合并吸收的历史行（软删除） */
} sgent_t;

typedef struct {
    sgent_t e[SG]; /* 段表行 */
    int n;         /* 已插入的槽位数；只增不减，与基线行为一致 */
} sgt_t;

/* 初始化空段表。 */
void sg_init(sgt_t *t);

/* 追加一段 [start, start+len)。
 * 成功返回 1；t 为空、表满（n >= SG）、len <= 0 或 start+len 溢出时返回 0。 */
int sg_add(sgt_t *t, long start, long len);

/*
 * 后台合并：把表内所有相接/重叠的有效段归并成互不相交（也不相接）的
 * 规范段，按起点升序紧凑放在 e[0..k)，其余槽位 used 置 0。
 * 返回被吸收掉的有效段数（合并前有效段数 - 合并后段数）；
 * 对已经归并过的表重复调用是幂等的，返回 0。
 */
int sg_merge(sgt_t *t);

/* 当前有效段数（used == 1 的行数），即前端显示的“每个卷有多少段”。 */
int sg_count(const sgt_t *t);

/* 两个半开区间是否应当合并：重叠或首尾相接。纯整数运算，无副作用。 */
static inline int sg_pair_joinable(long s1, long l1, long s2, long l2)
{
    long e1 = s1 + l1;
    long e2 = s2 + l2;
    /* 半开区间相交（含端点相接）的对称判定 */
    return (s1 <= e2) && (s2 <= e1);
}

/*
 * 计算两段合并后的区间。可合并（含首尾相接）时返回 1，并写出
 * *out_start / *out_len；存在正间隔时返回 0 且不写输出。
 * 写出的长度满足 out_len = l1 + l2 - overlap。
 */
static inline int sg_merge_pair(long s1, long l1, long s2, long l2,
                               long *out_start, long *out_len)
{
    long e1 = s1 + l1;
    long e2 = s2 + l2;
    if (s1 > e2 || s2 > e1)
        return 0;
    {
        long lo = s1 < s2 ? s1 : s2;
        long hi = e1 > e2 ? e1 : e2;
        *out_start = lo;
        *out_len = hi - lo;
    }
    return 1;
}

#endif /* SEGMERGE_H */
