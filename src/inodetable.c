#include "inodetable.h"

#include <limits.h>
#include <stdlib.h>

/*
 * 节点表实现：直接下标表（节点号即槽号）。
 *
 * 历史缺陷：it_size 不校验 no 范围，直接 t->e[no] 下标。号超过容量时
 * 读到的是表外相邻内存（压测中表现为“越界一批返回的长度全错一位”，
 * 检查工具在取大小这一行报越界读）。修复原则：任何下标之前先做
 * [0, cap) 区间判定，非法号一律返回失败，热路径上只多一次比较。
 */

int it_init_cap(itt_t *t, size_t cap) {
    if (t == NULL) return 0;
    t->e = NULL;
    t->cap = 0;
    t->n = 0;

    /* 节点号对外是 int，容量超过 INT_MAX 无法用接口表达，直接拒绝。 */
    if (cap == 0 || cap > (size_t)INT_MAX) return 0;

    itent_t *e = (itent_t *)calloc(cap, sizeof(*e));
    if (e == NULL) return 0;

    t->e = e;
    t->cap = cap;
    t->n = 0;
    return 1;
}

int it_init(itt_t *t) {
    return it_init_cap(t, IT_DEFAULT_CAP);
}

void it_fini(itt_t *t) {
    if (t == NULL) return;
    free(t->e);
    t->e = NULL;
    t->cap = 0;
    t->n = 0;
}

itt_t *it_create(size_t cap) {
    itt_t *t = (itt_t *)calloc(1, sizeof(*t));
    if (t == NULL) return NULL;
    if (!it_init_cap(t, cap)) {
        free(t);
        return NULL;
    }
    return t;
}

void it_destroy(itt_t *t) {
    if (t == NULL) return;
    it_fini(t);
    free(t);
}

int it_alloc(itt_t *t) {
    if (t == NULL || t->e == NULL) return -1;
    /* 与旧实现一致：顺序扫描第一个未使用槽。默认表只有 32 槽；
     * 大规模灌数走 it_set/it_set_size 按号写入。 */
    for (size_t i = 0; i < t->cap; i++) {
        if (!t->e[i].used) {
            t->e[i].used = 1;
            t->e[i].mode = 0;
            t->e[i].size = 0;
            t->n++;
            return (int)i; /* cap <= INT_MAX，转换安全 */
        }
    }
    return -1;
}

int it_alloc_no(itt_t *t, int no) {
    if (t == NULL || t->e == NULL) return 0;
    if (no < 0 || (size_t)no >= t->cap) return 0;
    itent_t *p = &t->e[no];
    if (!p->used) {
        p->used = 1;
        p->mode = 0;
        p->size = 0;
        t->n++;
    }
    return 1;
}

int it_set(itt_t *t, int no, int mode, long size) {
    if (t == NULL || t->e == NULL) return 0;
    if (no < 0 || (size_t)no >= t->cap) return 0;
    itent_t *p = &t->e[no];
    if (!p->used) {
        p->used = 1;
        t->n++;
    }
    p->mode = mode;
    p->size = size;
    return 1;
}

int it_set_size(itt_t *t, int no, long size) {
    if (t == NULL || t->e == NULL) return 0;
    if (no < 0 || (size_t)no >= t->cap) return 0;
    itent_t *p = &t->e[no];
    if (!p->used) {
        p->used = 1;
        t->n++;
    }
    p->size = size;
    return 1;
}

int it_size(const itt_t *t, int no, long *size) {
    /* 参数防护：空表/空输出指针同样按失败处理。 */
    if (t == NULL || t->e == NULL || size == NULL) return 0;

    /* 修复核心：先判容量区间（no 是有符号 int，必须先拦负数），
     * 只有合法号才允许计算 &t->e[no]。这一行之前的旧代码直接下标，
     * 是检查工具报告越界读的位置。 */
    if (no < 0 || (size_t)no >= t->cap) return 0;

    const itent_t *p = &t->e[(size_t)no];
    if (!p->used) return 0; /* 号在容量内，但该节点尚未分配/落库 */

    /* 只读：通过 const 指针读取本节点自己的长度，不触碰任何字段。 */
    *size = p->size;
    return 1;
}

size_t it_cap(const itt_t *t) {
    return (t != NULL) ? t->cap : 0;
}

size_t it_count(const itt_t *t) {
    return (t != NULL) ? t->n : 0;
}

int it_used(const itt_t *t, int no) {
    if (t == NULL || t->e == NULL) return 0;
    if (no < 0 || (size_t)no >= t->cap) return 0;
    return t->e[no].used ? 1 : 0;
}
