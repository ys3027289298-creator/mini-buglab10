#ifndef HOLEFILL_H
#define HOLEFILL_H
#include <stddef.h>

/*
 * 空洞填充：服务端读路径上把空洞补零。
 *
 * 空洞是文件里从未写入的区间，读到空洞必须得到零。一次读可能跨多个
 * 空洞，也可能只压住某个空洞的一段边界；凡是与读区间有交集的空洞，
 * 其交集部分都要补零，补零位置必须与空洞的真实起止相符，空洞之外的
 * 既有内容保持不动。
 *
 * 空洞索引只描述“哪些区间必须读成零”，不会被填充动作删改；因此同一次
 * 填充不会伪造出空洞边界，后续读也仍然补零，不会读到上一次写进去的旧
 * 内容。filled 仅记录某个空洞是否曾被一次填充完整覆盖，供统计使用。
 *
 * 每次补零按填充表的一行记账：读区间、补零区段、补了多少字节；这些行
 * 同时进入填充日志（对应落对象存储的日志），前端通过读接口的返回值或
 * hf_last_fill_bytes 展示本次补了多少。
 */

#define HF       8    /* 同时登记的空洞片段上限 */
#define HF_LOG   16   /* 保留的填充记录环大小 */

typedef struct { long off; long len; int filled; } hfent_t;

/* 填充表的一行 / 填充日志的一条记录。 */
typedef struct {
    long read_off;   /* 触发放置的读（或显式填充）区间 */
    long read_len;
    long hole_off;   /* 本次补零区段 = 读区间与空洞的交集 */
    long hole_len;
    long bytes;      /* 该区段补了多少字节（等于 hole_len） */
} hf_fillrec_t;

typedef struct {
    hfent_t e[HF];
    int n;
    long reads;         /* hf_read 调用次数 */
    long fills;         /* 实际发生了补零的调用次数 */
    long filled_bytes;  /* 累计补零字节数 */
    long last_fill_bytes; /* 最近一次调用补了多少字节 */
    hf_fillrec_t log[HF_LOG];
    int  log_head;      /* 下一条记录写入位置 */
    long log_total;     /* 累计记录条数（可超过环大小） */
} hft_t;

void hf_init(hft_t *t);

/* 登记空洞 [off, off+len)。区间非法、与已有空洞重叠或表满时返回 0。 */
int hf_add(hft_t *t, long off, long len);

/*
 * 显式填充 [off, off+len)：与区间有交集的空洞，其交集部分被记为已补零。
 * 返回被触及的空洞片段数（不是字节数；字节数见 hf_last_fill_bytes）。
 * 区间非法返回 0。
 */
int hf_fill(hft_t *t, long off, long len);

/*
 * 读路径。[off, off+len) 内与空洞相交的字节被写为 0；空洞之外的字节保持
 * buf 原有内容（真实数据由块层/对象存储提供，本组件只补零）。
 * 返回本次补零的字节数；参数非法（含 len>0 但 buf 为 NULL）返回 -1。
 */
long hf_read(hft_t *t, long off, void *buf, long len);

/* off 是否落在某个已登记的空洞区间内。 */
int  hf_is_hole(const hft_t *t, long off);

/* 当前登记的空洞片段数。 */
int  hf_holes(const hft_t *t);

/* 最近一次读/填充补了多少字节（前端展示用）。 */
long hf_last_fill_bytes(const hft_t *t);

/* 累计补零字节数。 */
long hf_filled_bytes(const hft_t *t);

/* 填充日志中尚保留的记录条数（最多 HF_LOG）。 */
int  hf_log_count(const hft_t *t);

/* 取第 i 条保留记录，0 为最旧；成功返回 1。 */
int  hf_log_get(const hft_t *t, int i, hf_fillrec_t *out);

#endif
