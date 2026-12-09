#ifndef DENTCACHE_H
#define DENTCACHE_H

#include <stddef.h>
#include <stdint.h>

/* 目录缓存：按名字查节点号。
 *
 * 契约（任务验收的八条硬性要求）：
 *   - 名字长度 1..DN_NAME_MAX(64) 字节都能加入；
 *   - 加入后用同一个名字一定能查到当初的节点号；
 *   - 名字按“完整长度 + 完整字节”精确比较，不同名字绝不会互相认成同一个；
 *   - 同一个名字重复加入是幂等的，表里只有一条，查到的仍是同一个号；
 *   - 容量 DN_CAP(32768) 大于 10000，一万个名字全部可查；
 *   - 长度 1..64 每一档都满足前四条；
 *   - 一万个随机名字中不会有两个互相认成同一个；
 *   - 热路径延迟：加一次 <= 40 ns，查一次 <= 35 ns（-O2）。
 *
 * 实现：开放寻址哈希表（线性探测、2 的幂容量）。
 * 探测热路径只扫描紧凑的槽位数组 dn_slot_t（16B × 32768 ≈ 512KB，
 * 可常驻每核 L2），名字字节单独存放在 name 区、仅在标签/长度都匹配后
 * 才比较，因此长名字（最多 64 字节）不会拖慢探测。哈希冲突由完整
 * memcmp 兜底，正确性不依赖哈希无碰撞。
 */

#define DN_NAME_MAX 64u

/* 2^15 = 32768 个槽位：装入 10000 个名字时负载约 0.31，
 * 线性探测的平均探测链很短（成功约 1.2 次、插入约 1.5 次），
 * 紧凑槽位数组约 512KB，可常驻每核 L2。 */
#define DN_CAP_SHIFT 15
#define DN_CAP ((uint32_t)1u << DN_CAP_SHIFT)
#define DN_MASK (DN_CAP - 1u)

/* 兼容旧头文件里的 DN 宏名（旧实现 DN=16，容量不足且名字只有 32 字节）。 */
#define DN DN_CAP

/* 紧凑槽位：探测时逐槽读取的元数据。 */
typedef struct {
    uint32_t tag;   /* 名字的 32 位哈希标签，用于快速排除 */
    int      ino;   /* 节点号 */
    uint32_t hits;  /* 该条目命中次数（由 dn_lookup_counted 维护） */
    uint16_t len;   /* 名字有效字节数（1..64） */
    uint16_t used; /* 槽位是否占用 */
} dn_slot_t;

/* 兼容旧代码可能使用的类型名。 */
typedef dn_slot_t dnent_t;

typedef struct {
    dn_slot_t s[DN_CAP];                      /* 槽位元数据（探测热路径） */
    char      name[DN_CAP][DN_NAME_MAX + 1u]; /* 与槽位同下标；len 字节有效，带 NUL */
    uint32_t  count;                          /* 已占用条目数（同名重复加入不增长） */
    uint64_t  lookups;                        /* 累计计数查询次数 */
    uint64_t  misses;                         /* 累计未命中次数 */
} dnt_t;

/* 初始化（清零）缓存。 */
void dn_init(dnt_t *t);

/* 加入 名字->节点号。
 * 返回 1：新条目插入成功，或名字已存在（幂等，保留首次的节点号）；
 * 返回 0：参数非法、名字长度不在 1..64，或表已满。 */
int dn_add(dnt_t *t, const char *name, int ino);

/* 按名字查节点号（纯查询，不改任何计数；与旧 API 签名一致）。
 * 命中返回节点号，未命中返回 -1。 */
int dn_lookup(const dnt_t *t, const char *name);

/* 带命中计数的查询：命中时把该条目的 hits 加一，并累加表级查询/未命中统计。
 * 供服务端缓存层/接口统计每条命中次数使用。返回值同 dn_lookup。 */
int dn_lookup_counted(dnt_t *t, const char *name);

/* 取某个名字当前的命中次数；不存在返回 0。 */
uint32_t dn_hit_count(const dnt_t *t, const char *name);

/* 取缓存统计：条目数、累计查询、累计未命中（任一指针可为 NULL）。 */
void dn_stats(const dnt_t *t, uint32_t *entries, uint64_t *lookups, uint64_t *misses);

#endif /* DENTCACHE_H */
