#ifndef READREPAIR_H
#define READREPAIR_H

#include <stddef.h>

/*
 * 读修复（read repair）
 * --------------------
 * 一个块在数据库副本表里有 copies 份副本，每份副本有独立的健康状态。
 * 服务端读路径读到坏块时，旧实现直接返回失败，没有去读另外两份好副本，
 * 于是出现“坏一份/坏两份都读失败，压测失败数是实际三十倍”的缺陷。
 *
 * 本组件的设计契约（验收矩阵）：
 *   - 坏副本数 bad < copies 时，至少还有一份好副本 -> 读成功，数据取自好副本；
 *   - 坏副本数 bad == copies（全部坏）时才读失败；
 *   - rr_repair 每调用一次修复一份坏副本，坏副本恢复为好、内容指纹恢复；
 *   - 每次修复消耗 1 单位“副本额度”，额度总额度 = rr_init 设定的 copies，
 *     额度用尽后 rr_repair 返回 0，修复次数不可能超过副本数；
 *   - copies 取 1..9、bad 取 0..copies 的每一档都满足上述规则；
 *   - 单次读为纯内存扫描，O(copies) 且 copies <= RR_MAX_COPIES，远低于 200us。
 *
 * 组件本身不做文件/网络 IO：逐副本健康表就是“数据库副本表”的内存模型，
 * rr_log_rec_t 记录就是“修复日志”的一条（服务端落修复表 / 转存对象存储时
 * 用 rr_log_format 序列化为 JSONL），rr_replica_health 供前端按接口逐份展示。
 */

#define RR_MAX_COPIES 16   /* 支持的最大副本数（验收矩阵只到 9） */
#define RR_LOG_CAP    64   /* 组件内修复日志环形容量；超出后由服务端转存对象存储 */

enum rr_health {
    RR_REPLICA_BAD  = 0,   /* 坏副本：读不可用、内容指纹失效 */
    RR_REPLICA_GOOD = 1    /* 好副本：可读且内容指纹一致 */
};

/* 一条修复日志：对应“修复日志进对象存储”的一行记录 / 数据库修复表一行。 */
typedef struct {
    int seq;          /* 全局修复序号（从 1 开始，含被拒绝的调用） */
    int replica;      /* 被修复的副本下标 [0,copies)；拒绝时为 -1 */
    int copies;       /* 该块的副本总数 */
    int bad_before;   /* 本次调用前的坏副本数 */
    int quota_left;   /* 本次调用后剩余副本额度 */
    int result;       /* 1 = 修复成功；0 = 被拒绝（无坏副本或额度用尽） */
} rr_log_rec_t;

typedef struct {
    /* ===== 基线 API 的三个字段，名称与类型保持不变（调用方可直接赋值） ===== */
    int bad;        /* 当前坏副本数 k */
    int repaired;   /* 累计成功修复次数（== 已消耗副本额度） */
    int copies;     /* 副本数 N */

    /* ===== 副本额度（修复消耗副本额度，且总额不超过 copies） ===== */
    int quota;         /* 副本额度总额，rr_init 时置为 copies */
    int quota_used;    /* 已消耗额度（与 repaired 同步递增） */
    int repair_denied; /* 被拒绝的修复调用数（无坏副本 / 额度用尽） */

    /* ===== 服务端读路径统计（压测审计、接口监控用） ===== */
    int reads;            /* rr_read / rr_server_read 调用总数 */
    int read_ok;          /* 读成功次数（至少一份好副本） */
    int read_fail;        /* 读失败次数（仅当全部副本都坏） */
    int recoverable_hits; /* 读到坏副本但仍从好副本成功的次数（旧逻辑会误判） */
    int last_src;         /* 最近一次成功读实际取数的副本下标；失败为 -1 */
    int last_bad_seen;    /* 最近一次读扫描途中遇到的坏副本数 */

    /* ===== 副本表：每份副本的健康状态与内容指纹（落数据库 replica 表） ===== */
    unsigned char health[RR_MAX_COPIES]; /* RR_REPLICA_GOOD / RR_REPLICA_BAD */
    unsigned int  fp[RR_MAX_COPIES];     /* 各副本块内容指纹；好副本 == good_fp */
    unsigned int  good_fp;               /* 好数据的标准指纹 */

    /* ===== 修复日志环形缓冲（服务端转存对象存储的记录源） =====
     * log[] 保留最近 RR_LOG_CAP 条；log_total 是累计追加条数（只增），
     * log_n 是当前环内可按时间序读取的条数（<= RR_LOG_CAP）。
     * 服务端读路径应把每条日志（或整个环）序列化为 JSONL 后转存对象存储。 */
    rr_log_rec_t log[RR_LOG_CAP];
    int log_n;      /* 环内当前有效条数 */
    int log_total;  /* 自 rr_init 起累计日志条数（== 修复调用总数） */
    int log_head;   /* 环形下一个写入位置；环满时也是最旧记录位置 */
} rr_t;

/* 初始化一个 copies 份副本的读修复状态：所有副本健康、内容一致、额度 = copies。
 * copies 合法范围为 1..RR_MAX_COPIES；传入 <=0 时按 1 处理（内部模型），
 * r->copies 仍保留调用方传入值以兼容基线字段语义。 */
void rr_init(rr_t *r, int copies);

/* 读路径核心：只要坏副本数 < copies（存在好副本）就返回 1，
 * 数据取自扫描到的第一份健康且指纹一致的副本，来源下标记入 r->last_src；
 * 全部副本都坏返回 0。本函数不修改副本健康状态（修复走 rr_repair）。 */
int rr_read(rr_t *r);

/* 修复一份坏副本：恢复其健康状态与内容指纹，坏副本数减一，消耗 1 单位额度。
 * 返回 1 = 修复成功；返回 0 = 没有坏副本或副本额度已用尽（不消耗额度）。
 * 每次调用（含被拒绝）都会追加一条修复日志。 */
int rr_repair(rr_t *r);

/* 服务端读路径入口：preferred 为首选副本（通常是主副本）下标，传 -1 表示
 * 不指定。首选健康时直接用首选，否则逐份故障转移到好副本。
 * 成功返回取数副本下标（>=0，*out_fp 写入内容指纹，可为 NULL）；全坏返回 -1。
 * 统计与判定和 rr_read 完全共用。 */
int rr_server_read(rr_t *r, int preferred, unsigned int *out_fp);

/* 读路径 + 读修复一体化（服务端实际接线）：先读，成功后把途中发现的坏副本
 * 逐份 rr_repair 修好（受额度约束）。返回读结果 1/0；repaired_n 输出本次
 * 修复份数（可为 NULL）。 */
int rr_read_with_repair(rr_t *r, int *repaired_n);

/* 测试/接口配置：显式设置第 idx 份副本的健康状态，并同步坏副本计数。 */
void rr_set_replica(rr_t *r, int idx, int good);

/* 按坏副本数配置：前 bad 份副本标坏（指纹失效），其余为好。
 * bad 会被钳制到 [0, copies]（copies 异常时按内部容量钳制）。 */
void rr_set_bad_count(rr_t *r, int bad);

/* 前端按接口取每份副本的健康状态：返回 RR_REPLICA_GOOD/BAD；下标非法返回 -1。 */
int rr_replica_health(const rr_t *r, int idx);

/* 取某份副本的内容指纹（坏副本/非法下标返回 0）。 */
unsigned int rr_replica_fp(const rr_t *r, int idx);

/* 剩余副本额度。 */
int rr_quota_left(const rr_t *r);

/* 环内可读取的日志条数（最近 RR_LOG_CAP 条）。 */
int rr_log_count(const rr_t *r);

/* 自初始化起累计的日志条数（含被拒绝的修复调用，可能大于 RR_LOG_CAP）。 */
int rr_log_total(const rr_t *r);

/* 按时间序取第 i 条环内日志（0 <= i < rr_log_count）；i 非法返回 NULL。 */
const rr_log_rec_t *rr_log_get(const rr_t *r, int i);

/* 把一条修复日志序列化为一行 JSONL（对象存储 / 日志接口的记录格式），
 * 返回写入 buf 的字符数（不含结尾 '\0'）；空间不足返回 -1。 */
int rr_log_format(const rr_log_rec_t *rec, char *buf, size_t cap);

#endif /* READREPAIR_H */
