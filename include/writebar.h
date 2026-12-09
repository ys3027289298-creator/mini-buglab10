#include <stddef.h>
#include <stdatomic.h>
/*
 * 写屏障：屏障返回成功时，屏障之前提交的写必须全部落盘。
 *
 * 三个单调量：
 *   seq     已提交写的最大序号（每笔写 +1）
 *   durable 已确认落盘写的最大序号（wb_flush 推进）
 *   pending 已提交但尚未落盘的写笔数
 *
 * 屏障语义：抓快照 s = seq，自旋等 pending 归零（序号 <= s 的写
 * 全部落盘），再把屏障点 durable 记进屏障表后才返回成功。
 * 屏障期间新到的写计入下一轮，不影响本次屏障的正确性。
 */
typedef struct {
    _Atomic unsigned long seq;     /* 已提交最大序号 */
    _Atomic unsigned long durable; /* 已落盘最大序号（屏障表水位） */
    _Atomic long pending;          /* 提交未落盘笔数 */
    _Atomic unsigned long last;    /* 最近提交的扇区号 */
} wb_t;

void          wb_init(wb_t *w);
unsigned long wb_write(wb_t *w, unsigned long sec);
unsigned long wb_flush(wb_t *w);                 /* 一笔写完成落盘，返回其扇区号 */
int           wb_barrier(wb_t *w);               /* 等之前的写全部落盘，成功返回 1 */
unsigned long wb_last(const wb_t *w);            /* 最近提交的扇区号 */
unsigned long wb_durable_seq(const wb_t *w);     /* 屏障表已记录的落盘水位 */
unsigned long wb_pending(const wb_t *w);         /* 尚未落盘的笔数 */
int           wb_is_durable(const wb_t *w, unsigned long seq);
