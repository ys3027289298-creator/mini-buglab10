#ifndef SPARSE_H
#define SPARSE_H
#include <stddef.h>

/*
 * 稀疏文件：只记录真正写到的区域，空洞不占块，读空洞返回零。
 *
 * 内部按 4KiB 逻辑页开寻址哈希建索引，每页再切 8 个 512B 子槽，
 * 用一个字节的位图记录该页里哪些子槽被写过。写入只标记命中的子槽，
 * 绝不扫描、也不计入两个写位置之间的空洞，因此跳跃写是 O(1)。
 *
 * 上报占用时按调用方给定的块大小实时换算（见 sp_alloc_blocks），
 * 同一份元数据可在 4KiB 以及 4MiB~64MiB 任意块大小下得到正确块数。
 * 真实系统里块内容进对象存储，这里只跟踪“是否写过”，故读到数据区
 * 给非零占位字节、读到空洞给零。
 */

#define SP_PAGE   4096                /* 哈希索引的逻辑页大小 */
#define SP_SUB    512                 /* 子槽粒度：一页切 8 个 512B 子槽 */
#define SP_SUBS   (SP_PAGE / SP_SUB)  /* = 8，位图正好一个字节 */
#define SP_HSLOT  16384               /* 开寻址哈希槽位，须为 2 的幂 */

typedef struct {
    long key;             /* 逻辑页号（偏移 / SP_PAGE） */
    unsigned char map;    /* 位掩码：某位为 1 表示对应 512B 子槽被写过 */
    int used;
} sp_page;

typedef struct {
    long size;            /* 逻辑文件大小：按最高写入位置算，含空洞 */
    int  npages;          /* 已建索引的页数（去重后的实页条目数） */
    sp_page tab[SP_HSLOT];
} sp_t;

void sp_init(sp_t *f);
/* 写 [off, off+len)；只给命中的子槽计占用，空洞不计块。成功返回 1。 */
int  sp_write(sp_t *f, long off, long len);
/* 给定上报块大小 blk（>= SP_PAGE），返回真正落到数据的去重块数。 */
long sp_alloc_blocks(const sp_t *f, int blk);
/* 实际写到内容占用的字节数（按 512B 子槽取整），空洞不含在内。 */
long sp_alloc_bytes(const sp_t *f);
long sp_size(const sp_t *f);
/* off 处是否为空洞（未写过或越界都算空洞）。 */
int  sp_is_hole(const sp_t *f, long off);
/* 读 [off, off+len) 到 buf：数据区给占位字节，空洞补零。成功返回 1。 */
int  sp_read(const sp_t *f, long off, void *buf, long len);

#endif
