#ifndef REFWALK_H
#define REFWALK_H

#include <stddef.h>

/*
 * refwalk —— 引用关系图的可达性遍历。
 *
 * 引用关系落数据库引用表，服务端把引用表加载到内存后，
 * 用本模块做沿引用边的可达性判定（GC 标记 / 前端引用关系 / 遍历日志）。
 *
 * 图模型：有向图，对象 id 为非负整数，rw_link 追加一条 from -> to 引用。
 * 底层用追加式引用表 + 前向星邻接索引，支持：
 *   - 任意跳数（两跳、多跳、长链）
 *   - 环与自引用（visited 去重，不会死循环）
 *   - 任意规模（id / 边数动态增长，可达百万对象）
 */

#define RW 8

typedef struct { int from; int to; } rwlink_t;

typedef struct rwt {
    /* 追加式引用表（数据库引用表的内存镜像） */
    rwlink_t *links;
    size_t    n;          /* 已写入的引用条数（保留原字段名） */
    size_t    cap_links;

    /* 前向星邻接索引：
     * head[id]       = 对象 id 的第一条出边在边数组中的下标，-1 表示无出边
     * edge_to[e]     = 边 e 的目标对象 id
     * edge_next[e]   = 同一起点下一条出边的下标 */
    int      *head;
    int      *edge_to;
    int      *edge_next;
    size_t    cap_nodes;  /* head 容量，按出现过的最大对象 id + 1 增长 */
} rwt_t;

/* 初始化 / 释放。rw_init 后所有字段为空；rw_destroy 释放全部动态数组。 */
void rw_init(rwt_t *t);
void rw_destroy(rwt_t *t);

/* 追加一条引用 from -> to。成功返回 1；t 为空、id 为负或内存不足返回 0。 */
int rw_link(rwt_t *t, int from, int to);

/* 从 start 出发沿引用边能否到达 obj。
 * start == obj（零长路径或显式自引用）返回 1；
 * 有环安全；最坏 O(V+E)，命中目标可提前返回。 */
int rw_reachable(const rwt_t *t, int start, int obj);

/* 直接引用关系（前端“每个对象的引用关系”接口）：
 * rw_out_count 返回 id 的出边条数（含重复引用行）；
 * rw_out_links 把目标 id 依次写入 out，最多 cap 个，返回写入条数。 */
size_t rw_out_count(const rwt_t *t, int id);
size_t rw_out_links(const rwt_t *t, int id, int *out, size_t cap);

/* 引用总条数。 */
size_t rw_edge_count(const rwt_t *t);

/* 还原一条 start -> obj 的最短路径（BFS 父指针），节点序列写入 out[0..hops]。
 * 返回跳数 hops（out 中节点数为 hops+1）；start == obj 返回 0；
 * 不可达返回 -1；cap 不足以容纳路径返回 -2。 */
int rw_path(const rwt_t *t, int start, int obj, int *out, int cap);

#endif /* REFWALK_H */
