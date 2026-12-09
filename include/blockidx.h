/* 块索引：按逻辑块号查物理块号。
 *
 * 读路径上的内存索引，持久化在数据库的块索引表中；本模块只负责
 * 进程内的 logical block -> physical block 映射。
 *
 * 语义契约（见 tests/blockidx_accept.c 的验收）：
 *   - bi_set  写入/更新一条映射；同一逻辑块重复写入只更新物理块号；
 *   - bi_del  删除一条映射，删除后 bi_get 必返回 -1，且槽位中的旧
 *             物理块号被物理清除，不会再被任何探测路径返回；
 *   - 删除后重新 bi_set 同一逻辑块，返回的是新写入的物理块号，
 *             绝不沿用删除前的旧值；
 *   - bi_count 恒等于当前有效条目数；
 *   - 容量档位由 bi_init_cap / bi_create 指定，从 32 到 10,000,000
 *     每一档语义一致；条目数超过容量的 70% 时自动翻倍扩容并重哈希。
 *
 * 实现：开放寻址 + 线性探测 + 后向移位删除（backward-shift），
 * 容量为 2 的幂，用掩码取模。删除不使用墓碑：被删槽立即清空，
 * 同簇后续条目前移补洞，因此表中不存在“已删除但仍可命中”的槽。
 *
 * 线程模型：单写者 / 多读者需由调用方在外层同步（例如读写锁或
 * RCU），查询热路径不加锁以满足 ~40ns 的预算。
 *
 * 逻辑块号约定为非负 long（块编号）；负键视为非法参数。
 */
#ifndef BLOCKIDX_H
#define BLOCKIDX_H

#include <stddef.h>
#include <stdint.h>

/* 默认/最小容量档位，与旧版固定表 BI=32 一致。 */
#define BI 32
#define BI_MIN_CAP 32u
#define BI_DEFAULT_CAP BI_MIN_CAP

/* 负载因子阈值：n >= cap * 7/10 时，新插入触发扩容。 */
#define BI_LOAD_NUM 7u
#define BI_LOAD_DEN 10u

typedef struct bi_slot {
    uint64_t key;   /* 逻辑块号的位表示；BI_EMPTY_KEY 表示空槽 */
    long     phys;  /* 物理块号；仅 key 有效时可读 */
} bi_slot_t;

#define BI_EMPTY_KEY UINT64_MAX

typedef struct bitab {
    bi_slot_t *slots;    /* 槽数组，长度 cap */
    size_t      cap;     /* 槽位数，恒为 2 的幂 */
    size_t      mask;    /* cap - 1，哈希取模用 */
    size_t      n;       /* 当前有效条目数 */
    size_t      threshold; /* 扩容阈值 = cap * BI_LOAD_NUM / BI_LOAD_DEN */
} bitab_t;

/* 栈/内嵌生命周期：bi_init 以默认档位 32 初始化（可自动扩容）。 */
void bi_init(bitab_t *t);

/* 以期望容量档位 cap 初始化：实际槽数为不小于 max(32, cap) 的最小
 * 2 的幂。cap=32 -> 32 槽；cap=10,000,000 -> 16,777,216 槽。
 * 成功返回 1，参数非法或分配失败返回 0（t 被置为安全的空状态）。 */
int  bi_init_cap(bitab_t *t, size_t cap);

/* 释放 bi_init / bi_init_cap 持有的槽数组。可重复调用。 */
void bi_fini(bitab_t *t);

/* 堆生命周期的便捷包装。 */
bitab_t *bi_create(size_t cap);
void      bi_destroy(bitab_t *t);

/* 写入或更新映射。logic < 0 或分配失败返回 0；成功返回 1。 */
int  bi_set(bitab_t *t, long logic, long phys);

/* 删除映射。删除成功返回 1；键不存在或参数非法返回 0。 */
int  bi_del(bitab_t *t, long logic);

/* 查询物理块号；命中返回物理块号（非负），未命中/非法返回 -1。 */
long bi_get(const bitab_t *t, long logic);

/* 当前有效条目数（与实际有效条数严格相等）。 */
size_t bi_count(const bitab_t *t);

/* 当前槽位容量（扩容后会变大）。 */
size_t bi_slots(const bitab_t *t);

/* 遍历所有有效条目。回调返回非 0 时提前停止。
 * 返回实际访问到的条目数。 */
int  bi_foreach(const bitab_t *t,
                int (*fn)(long logic, long phys, void *ctx),
                void *ctx);

#endif /* BLOCKIDX_H */
