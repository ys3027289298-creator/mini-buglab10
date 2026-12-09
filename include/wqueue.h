#ifndef WQUEUE_H
#define WQUEUE_H

#include <stddef.h>

/* 写盘队列：按扇区号排队，合并“真正相邻”的写区间。
 *
 * 合并语义（wq_merge）：
 *  - 同一个扇区起点的两次写是两条独立写记录，绝不合并。
 *    即使 sec/len 完全相同，也代表两次不同时刻的写，后写的内容必须保留，
 *    不能被当成重复项丢掉。
 *  - 只有区间首尾严格相接（a.sec + a.len == b.sec）的两条写才合并；
 *    合并后起点取靠前者、长度相加，所有写的长度总量不变。
 *  - 乱序加入的条目先按扇区起点稳定排序（同起点保持入队顺序），再线性归并。
 *  - wq_merge 的返回值是本次实际发生的合并动作数，只数真正相邻的那些。
 *
 * WQ 是队列默认容量（条数，内联数组）。验收脚本可用 -DWQ=<档位> 重编
 * 同一套代码，容量从 16 到 4096 的每一档都走相同实现。
 */
#ifndef WQ
#define WQ 16
#endif

/* 本版本队列条目带合并溯源字段 seq/parts（旧基线头文件没有，测试据此可选检查）。 */
#define WQUEUE_HAS_PARTS 1

typedef struct {
    unsigned long sec;   /* 起始扇区号（以扇区为单位） */
    int len;             /* 写长度（扇区数，正常为正） */
    int used;            /* 槽位是否在用 */
    unsigned long seq;   /* 溯源序号：该组首条原始写的序号；wq_add 置 0 */
    int parts;           /* 该组包含的原始写条数：未合并为 1，每合并一次累加 */
} wqent_t;

typedef struct { wqent_t e[WQ]; int n; } wqt_t;

void wq_init(wqt_t *t);
int  wq_add(wqt_t *t, unsigned long sec, int len);
/* 与 wq_add 相同，额外带上写序号，供落盘记录与对象存储逐条核对。 */
int  wq_add_seq(wqt_t *t, unsigned long sec, int len, unsigned long seq);
/* 合并真正相邻的写；返回合并动作数。合并后数组压缩为存活组，n 为组数。 */
int  wq_merge(wqt_t *t);
/* 出队/消费后清空计数（内联数组不持有动态内存，无需释放）。 */
void wq_reset(wqt_t *t);

#endif /* WQUEUE_H */
