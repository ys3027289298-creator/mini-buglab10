#ifndef INODETABLE_H
#define INODETABLE_H

#include <stddef.h>

/*
 * 节点表（inode/node table）：服务端按节点号取节点元数据（模式与大小）。
 *
 * 业务位置：服务端文件路径解析出节点号后在本表取大小；节点记录由数据库
 * 的节点表载入；前端经接口按节点号显示每个文件的大小。因此“按节点号取
 * 大小”是读路径上的热函数，越界下标的后果是读到相邻节点（或相邻内存）
 * 的长度，且检查工具会在取大小那一行报越界读。
 *
 * 容量契约（tests/inodetable_accept.c 对每条指标做端到端验收）：
 *   1. 节点号合法区间为 [0, cap)。no<0 或 no>=cap（号超过容量）时
 *      it_size 必须返回失败(0)，任何情况下都不得越界下标；
 *   2. 区间内且已分配的号，it_size 返回 1，并写出“该节点自己”的 size；
 *   3. it_size 是 const 只读查询：不改表、不改条目，整表指纹前后一致；
 *   4. 同一个号取两次（乃至多次）结果完全相同；
 *   5. 单次取大小只有一次有界下标与字段读，release 构建批均 <= 25ns；
 *   6. 一百万个随机号（含大量越界号）在 ASan/UBSan 下零越界读；
 *   7. 容量从 32 到 1,000,000 的每个档位都满足前四条；
 *   8. 每个容量档位下节点号 0 .. cap-1 逐个满足前三条。
 *
 * 历史接口 it_init / it_alloc / it_size 的签名保持不变；it_init 现在以
 * 默认档位 IT=32 在堆上分配槽数组（与旧版内嵌 IT 个槽语义一致），使用
 * 完用 it_fini 释放。需要其它容量时用 it_init_cap。
 *
 * 线程模型：单写者、多读者需由调用方在外层同步；热查询路径不加锁，
 * 以满足 25ns 预算。
 */

/* 默认/最小容量档位，与旧版固定表 #define IT 32 一致。 */
#define IT 32
#define IT_DEFAULT_CAP IT

typedef struct {
    int   used;   /* 槽位是否已分配（对应数据库中存在该节点记录） */
    int   mode;   /* 节点模式（类型/权限） */
    long  size;   /* 节点大小（字节）：按节点号取的就是这个字段 */
} itent_t;

typedef struct itt {
    itent_t *e;   /* 槽数组，长度 cap；e[no] 即节点号 no 的记录 */
    size_t   cap; /* 容量：合法节点号上界，0 <= no < cap */
    size_t   n;   /* 已分配（used）条目数 */
} itt_t;

/* 生命周期 -------------------------------------------------------------- */

/* 以默认容量 IT(=32) 初始化；成功返回 1，参数/分配失败返回 0。 */
int  it_init(itt_t *t);

/* 以指定容量档位 cap 初始化（槽数恰为 cap，不做取整）。
 * cap 必须在 [1, INT_MAX]；成功返回 1，失败时 t 被置为安全空状态。 */
int  it_init_cap(itt_t *t, size_t cap);

/* 释放槽数组并复位；可重复调用，对 NULL 安全。 */
void it_fini(itt_t *t);

/* 堆生命周期包装；失败返回 NULL。 */
itt_t *it_create(size_t cap);
void   it_destroy(itt_t *t);

/* 分配与载入 ------------------------------------------------------------ */

/* 分配第一个空闲节点号（保持旧实现“扫描首个 !used 槽”的语义）。
 * 成功返回节点号 [0, cap)；表满或参数非法返回 -1。 */
int  it_alloc(itt_t *t);

/* 显式占用指定节点号（按数据库节点记录的原始号载入）。
 * 号越界/参数错返回 0；槽位转为已用并清零元数据，返回 1。 */
int  it_alloc_no(itt_t *t, int no);

/* 写入节点元数据（同时把槽位置为已用）。号越界返回 0，成功返回 1。 */
int  it_set(itt_t *t, int no, int mode, long size);

/* 只写大小（载入/回填长度）。号越界返回 0，成功返回 1。 */
int  it_set_size(itt_t *t, int no, long size);

/* 按节点号取大小（核心修复点）：
 *   命中且已分配 -> 返回 1，*size = t->e[no].size（自己的长度）；
 *   号越界/负数/未分配/参数非法 -> 返回 0（失败），不写 *size，
 *   且保证不会对 e[no] 做任何越界访问。 */
int  it_size(const itt_t *t, int no, long *size);

/* 观测接口（均做边界与空指针保护）。 */
size_t it_cap(const itt_t *t);
size_t it_count(const itt_t *t);
int    it_used(const itt_t *t, int no);

#endif /* INODETABLE_H */
