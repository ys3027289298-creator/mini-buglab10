#ifndef FMSTORE_H
#define FMSTORE_H
#include "fiemap.h"
#include <stddef.h>

/*
 * 服务端读路径上的区间映射落点：
 *
 *   逻辑字节偏移 --fm_lookup64--> 区间(phys, start, len)
 *                --物理寻址--> 物理块介质上的字节
 *
 * 介质模型：fmvolume_t 是一块线性物理存储，每块 blk_size 字节；
 * 区间条目 phys 是起始物理块号，区间内第 k 个逻辑字节落在
 *   物理地址 phys * blk_size + (off - start)
 * （区间长度可跨块；测试与演示把 blk_size 取大或让每段小于块长。）
 *
 * 报告中的事故链路：接缝偏移被旧映射判给前一段 -> 读路径拿到前一段的
 * phys -> 读到前一段写入的内容，与该偏移应有的内容不一致。本模块的
 * 读写全部经过修复后的 fm_find，接缝处自然走后一段的物理区。
 */

#define FM_BLK_DEFAULT 4096u

typedef struct {
    unsigned char *data;   /* 物理介质字节数组 */
    size_t         size;   /* 总字节数 */
    size_t         blk_size;
} fmvolume_t;

/* total_bytes 必须是 blk_size 的整数倍且 >0；成功 1。 */
int  fm_vol_init(fmvolume_t *v, size_t total_bytes, size_t blk_size);
void fm_vol_destroy(fmvolume_t *v);

/* 把一个区间内偏移 off 换算成物理地址；越界返回 -1。 */
long fm_phys_addr(const fmvolume_t *v, const fment_t *ent, long off);

/* 单字节读/写（经区间映射）；未命中区间或物理越界返回 -1，成功 0。 */
int  fm_read_byte(const fmvolume_t *v, const fmt_t *m, long off, unsigned char *out);
int  fm_write_byte(const fmvolume_t *v, const fmt_t *m, long off, unsigned char b);

/*
 * 连续 n 字节读/写，自动按区间边界拆分（一次范围可以跨过若干接缝，
 * 每一段都用当时偏移查到的区间寻址）。
 * 全部字节都落在已映射区间内时返回 n；任一位置是空洞/越界返回 -1。
 */
long fm_read_at(const fmvolume_t *v, const fmt_t *m, long off, void *buf, size_t n);
long fm_write_at(fmvolume_t *v, const fmt_t *m, long off, const void *buf, size_t n);

#endif /* FMSTORE_H */
