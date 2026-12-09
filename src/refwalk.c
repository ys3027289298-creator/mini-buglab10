#include "refwalk.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * 缺陷修复说明：
 * 旧实现 rw_reachable 只扫描引用表中 from==start 且 to==obj 的边，
 * 即只查一跳。于是 1 -> 2 -> 3 这类两跳路径被判为不可达：
 * GC 据此把仍被引用的对象回收，槽位复用后读到别人的数据。
 *
 * 新实现：rw_link 维护追加式引用表和前向星邻接索引；
 * rw_reachable 在内存图上做带位图 visited 的迭代 DFS，
 * 沿所有出边逐跳推进，环/自引用安全，多跳与长链均可到达。
 */

#define RW_INIT_EDGES 64
#define RW_INIT_NODES 64

void rw_init(rwt_t *t) {
    if (t == NULL) return;
    t->links = NULL;
    t->n = 0;
    t->cap_links = 0;
    t->head = NULL;
    t->edge_to = NULL;
    t->edge_next = NULL;
    t->cap_nodes = 0;
}

void rw_destroy(rwt_t *t) {
    if (t == NULL) return;
    free(t->links);
    free(t->head);
    free(t->edge_to);
    free(t->edge_next);
    rw_init(t);
}

/* 保证边数组至少能再容纳一条边。失败时原数组保持有效。 */
static int rw_grow_edges(rwt_t *t) {
    size_t cap = t->cap_links ? t->cap_links * 2 : RW_INIT_EDGES;
    if (cap < t->n + 1) cap = t->n + 1;

    rwlink_t *links = realloc(t->links, cap * sizeof(*links));
    int *to = realloc(t->edge_to, cap * sizeof(*to));
    int *next = realloc(t->edge_next, cap * sizeof(*next));

    if (links == NULL || to == NULL || next == NULL) {
        /* 成功扩容的新块（尚未挂回 t）需要释放；失败的 realloc 返回 NULL，
         * 对应的原指针仍保存在 t 中，不能在这里 free。 */
        if (links != t->links) free(links);
        if (to != t->edge_to) free(to);
        if (next != t->edge_next) free(next);
        return 0;
    }

    t->links = links;
    t->edge_to = to;
    t->edge_next = next;
    t->cap_links = cap;
    return 1;
}

/* 保证 head 容量覆盖对象 id（id 为非负 int）。新扩容槽位初始化为 -1。 */
static int rw_ensure_nodes(rwt_t *t, int id) {
    size_t need = (size_t)id + 1;
    if (need <= t->cap_nodes) return 1;

    size_t cap = t->cap_nodes ? t->cap_nodes * 2 : RW_INIT_NODES;
    while (cap < need) cap *= 2;

    int *head = realloc(t->head, cap * sizeof(*head));
    if (head == NULL) return 0;

    for (size_t i = t->cap_nodes; i < cap; i++) head[i] = -1;
    t->head = head;
    t->cap_nodes = cap;
    return 1;
}

int rw_link(rwt_t *t, int from, int to) {
    if (t == NULL || from < 0 || to < 0) return 0;
    if (t->n > (size_t)INT32_MAX) return 0; /* 边下标用 int 存储 */

    if (!rw_ensure_nodes(t, from) || !rw_ensure_nodes(t, to)) return 0;
    if (t->n >= t->cap_links && !rw_grow_edges(t)) return 0;

    int e = (int)t->n;
    t->links[e].from = from;
    t->links[e].to = to;
    t->edge_to[e] = to;
    t->edge_next[e] = t->head[from]; /* 头插：同一 from 的边按追加序反向串起 */
    t->head[from] = e;
    t->n++;
    return 1;
}

size_t rw_edge_count(const rwt_t *t) {
    return t ? t->n : 0;
}

size_t rw_out_count(const rwt_t *t, int id) {
    if (t == NULL || id < 0 || (size_t)id >= t->cap_nodes) return 0;
    size_t cnt = 0;
    for (int e = t->head[id]; e != -1; e = t->edge_next[e]) cnt++;
    return cnt;
}

size_t rw_out_links(const rwt_t *t, int id, int *out, size_t cap) {
    if (t == NULL || out == NULL || cap == 0 || id < 0 ||
        (size_t)id >= t->cap_nodes)
        return 0;
    size_t written = 0;
    for (int e = t->head[id]; e != -1 && written < cap;
         e = t->edge_next[e]) {
        out[written++] = t->edge_to[e];
    }
    return written;
}

/*
 * 可达性 DFS。每次查询使用独立的位图 visited 和栈，
 * 因此 rw_reachable 保持 const 语义、可被多线程并发调用
 * （图本身在查询期间不可变；调用方负责链接与查询的同步）。
 */
int rw_reachable(const rwt_t *t, int start, int obj) {
    if (t == NULL || start < 0 || obj < 0) return 0;
    if (start == obj) return 1; /* 零长路径；显式自引用同样命中 */
    if (t->cap_nodes == 0 || (size_t)start >= t->cap_nodes ||
        (size_t)obj >= t->cap_nodes)
        return 0;

    const size_t n = t->cap_nodes;
    const size_t words = (n + 63u) / 64u;

    uint64_t *seen = calloc(words, sizeof(*seen));
    int *stack = malloc(n * sizeof(*stack)); /* 每个节点至多入栈一次 */
    if (seen == NULL || stack == NULL) {
        free(seen);
        free(stack);
        return 0; /* 内存不足：调用方应按基础设施故障处理，不能当作“无路径” */
    }

    seen[(size_t)start >> 6] |= UINT64_C(1) << ((unsigned)start & 63u);
    size_t sp = 0;
    stack[sp++] = start;

    int found = 0;
    while (sp != 0) {
        int cur = stack[--sp];
        for (int e = t->head[cur]; e != -1; e = t->edge_next[e]) {
            int v = t->edge_to[e];
            if (v == obj) {
                found = 1;
                goto out;
            }
            if (v < 0 || (size_t)v >= n) continue; /* 防御：索引越界不遍历 */
            uint64_t bit = UINT64_C(1) << ((unsigned)v & 63u);
            size_t wi = (size_t)v >> 6;
            if (!(seen[wi] & bit)) {
                seen[wi] |= bit;
                stack[sp++] = v;
            }
        }
    }

out:
    free(seen);
    free(stack);
    return found;
}

int rw_path(const rwt_t *t, int start, int obj, int *out, int cap) {
    if (t == NULL || out == NULL || cap <= 0 || start < 0 || obj < 0)
        return -1;
    if (start == obj) {
        out[0] = start;
        return 0;
    }
    if (t->cap_nodes == 0 || (size_t)start >= t->cap_nodes ||
        (size_t)obj >= t->cap_nodes)
        return -1;

    const size_t n = t->cap_nodes;
    const size_t words = (n + 63u) / 64u;

    uint64_t *seen = calloc(words, sizeof(*seen));
    int *parent = malloc(n * sizeof(*parent));
    int *queue = malloc(n * sizeof(*queue));
    if (seen == NULL || parent == NULL || queue == NULL) {
        free(seen);
        free(parent);
        free(queue);
        return -1;
    }
    for (size_t i = 0; i < n; i++) parent[i] = -1;

    seen[(size_t)start >> 6] |= UINT64_C(1) << ((unsigned)start & 63u);
    parent[start] = start;
    size_t qh = 0, qt = 0;
    queue[qt++] = start;

    int hit = 0;
    while (qh < qt) {
        int cur = queue[qh++];
        for (int e = t->head[cur]; e != -1; e = t->edge_next[e]) {
            int v = t->edge_to[e];
            if (v < 0 || (size_t)v >= n) continue;
            uint64_t bit = UINT64_C(1) << ((unsigned)v & 63u);
            size_t wi = (size_t)v >> 6;
            if (seen[wi] & bit) continue;
            seen[wi] |= bit;
            parent[v] = cur;
            queue[qt++] = v;
            if (v == obj) {
                hit = 1;
                goto done;
            }
        }
    }

done:
    if (!hit) {
        free(seen);
        free(parent);
        free(queue);
        return -1;
    }

    /* 沿父指针数跳数并反向填入 out。 */
    int hops = 0;
    int cur = obj;
    while (cur != start) {
        int p = parent[cur];
        if (p < 0) { /* 理论不可达，防御 */
            free(seen); free(parent); free(queue);
            return -1;
        }
        hops++;
        cur = p;
        if (hops > (int)n) break;
    }
    if (cur != start || hops > cap - 1) {
        free(seen); free(parent); free(queue);
        return cur != start ? -1 : -2;
    }

    cur = obj;
    int idx = hops;
    for (;;) {
        out[idx--] = cur;
        if (cur == start) break;
        cur = parent[cur];
    }

    free(seen);
    free(parent);
    free(queue);
    return hops;
}
