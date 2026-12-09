#ifndef WQ_PIPE_H
#define WQ_PIPE_H

#include "wqueue.h"
#include "objstore.h"
#include <sqlite3.h>

/* 服务端写入路径上的写盘队列流水线：
 *
 *   接收写 wqp_write
 *       -> 内存 wqt_t（容量 WQ，满则自动 flush）
 *       -> wq_merge：只合并真正相邻的扇区区间
 *       -> 每个存活组写 SQLite 队列表 wq_landed / 回写 wq_writes
 *       -> 每个存活组作为一个对象写对象存储（本地 bucket 后端）
 *       -> 出队清空，队列深度归零
 *
 * 同扇区的多次写不会被合并：每次都是独立组、独立 DB 行、独立对象，
 * 内容按 seq 生成确定性负载，可逐条读回核对。
 */

#define WQ_BUCKET "wq-landed"
#define WQ_PAYLOAD 16   /* 每条原始写的确定性负载字节数（前 8 字节为 seq 小端） */

typedef struct {
    char queue[64];
    wqt_t q;                 /* 内存写盘队列 */
    sqlite3 *db;
    os_store_t os;
    unsigned long seq_next;  /* 本队列下一条写序号 */
    long long total_writes;
    long long total_landed;  /* 已落盘的原始写条数 */
    long long total_groups;  /* 已落盘合并组数 */
    long long total_merges;  /* wq_merge 累计返回值 */
    int batch_id;
    int last_merges;         /* 最近一次 wqp_flush 的合并动作数 */
    int last_groups;         /* 最近一次 flush 落盘组数 */
} wq_pipe_t;

/* 打开/创建数据库与对象存储根目录，并建好队列表。成功返回 0。 */
int  wqp_open(wq_pipe_t *p, const char *queue,
              const char *db_path, const char *obj_root);

/* 接收一条写：分配队列内 seq，先落 wq_writes 队列记录（landed=0），
 * 再入内存队列；队列满时自动合并落盘一批。成功返回 1，失败返回 0。 */
int  wqp_write(wq_pipe_t *p, unsigned long sec, int len, unsigned long tag);

/* 合并当前队列并把存活组持久化到数据库与对象存储，然后出队。
 * 返回落盘组数（>=0），出错返回 -1。 */
int  wqp_flush(wq_pipe_t *p);

/* 关闭数据库连接（对象存储后端无连接资源）。 */
void wqp_close(wq_pipe_t *p);

/* 批量场景把整个接收+落盘过程包在一个事务里，避免每条记录一次 fsync。
 * 服务端单请求路径不强制使用。成功返回 0。 */
int  wqp_begin(wq_pipe_t *p);
int  wqp_commit(wq_pipe_t *p);
int  wqp_rollback(wq_pipe_t *p);

/* 第 seq 条写的确定性负载：16 字节，前 8 字节是 seq 的小端表示，
 * 后 8 字节是由 seq 派生的校验模式，读回时可逐块核对。 */
void wqp_payload(unsigned long seq, unsigned char out[WQ_PAYLOAD]);

/* 读回一个落盘对象并按组内 seq..seq+parts-1 逐块校验负载。
 * 成功（长度与内容全部匹配）返回 0，否则返回 -1。 */
int  wqp_verify_object(const wq_pipe_t *p, const char *key,
                       unsigned long first_seq, int parts);

#endif /* WQ_PIPE_H */
