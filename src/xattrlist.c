#include "xattrlist.h"

#include <string.h>
#include <stdint.h>
#include <stdlib.h>

/*
 * xattrlist 实现：去重属性名集合。
 *
 * 旧实现的两个缺陷（题面描述的运行时现象）：
 *   - xl_add 每次都找一个空槽放入，同名也各占一槽，xl_list 逐槽拷贝，
 *     于是同一个名字在列表里出现多次（列表长度 > 实际条数）；
 *   - xl_list 只看 used 标志，没有去重、也没有与“按名查”一致的
 *     存活语义，删除路径缺失时已删项仍会被列出去。
 *
 * 本实现把“名字集合”做成单一事实来源：
 *   e[]  开放寻址散列表（线性探测），负责去重、按名查、删除定位；
 *   ord[] 紧凑存活槽号清单，负责 O(n) 的列表枚举，避免列表扫描
 *         整个 XL_CAP 槽数组（小表也能守住 60ns 预算）；
 *   删除用墓碑标记并维护 ord；墓碑积累到阈值时整体重建，保证探测链短。
 */

#define XL_MASK ((size_t)XL_CAP - 1u)
#define XL_DEAD_REBUILD 2048 /* 墓碑数达到该值即重建散列表 */

/* 名字长度（字节）：NULL/空/超过 XL_NAME_MAX 均返回 0。 */
static int xl_name_len(const char *name) {
    if (name == NULL)
        return 0;
    int n = 0;
    while (n < XL_NAME_MAX && name[n] != '\0')
        n++;
    if (name[n] != '\0')
        return 0; /* 第 65 个字节仍非 NUL：长度 > 64 */
    return n;
}

/* 确定性 64 位混合散列：整字读取 + 尾部补齐，分布足够均匀，
 * 避免顺序/前缀型名字在线性探测下聚成超长链。 */
static uint64_t xl_hash(const char *name, int len) {
    uint64_t h = 0x9E3779B97F4A7C15ULL ^ (uint64_t)((unsigned)len * 0x9E3779B97F4A7C15ULL);
    int i = 0;
    for (; i + 8 <= len; i += 8) {
        uint64_t w;
        memcpy(&w, name + i, sizeof(w));
        h ^= w;
        h *= 0x9E3779B97F4A7C15ULL;
        h ^= h >> 32;
    }
    if (i < len) {
        uint64_t w = 0;
        memcpy(&w, name + i, (size_t)(len - i));
        h ^= w;
        h *= 0x9E3779B97F4A7C15ULL;
    }
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBULL;
    h ^= h >> 31;
    return h ? h : 1ULL; /* 0 保留给“空散列”语义（本实现主要靠 state 判空） */
}

/* 沿探测链查找存活同名槽；找到返回槽号，遇到空槽返回 -1，
 * 整条环都没遇到空槽（表被墓碑/存活占满）返回 -2。 */
static int xl_find_slot(const xlt_t *t, uint64_t h, const char *name) {
    size_t i = (size_t)h & XL_MASK;
    for (int probe = 0; probe < XL_CAP; probe++) {
        const xlent_t *e = &t->e[i];
        if (e->state == XL_SLOT_ALIVE) {
            if (e->hash == h && strcmp(e->name, name) == 0)
                return (int)i;
        } else if (e->state == XL_SLOT_EMPTY) {
            return -1; /* 探测终止：该名字不存在 */
        }
        /* XL_SLOT_DEAD：跳过墓碑继续探测 */
        i = (i + 1) & XL_MASK;
    }
    return -2;
}

/* 重建：把全部存活条目按原名字重新插入清零后的散列表，并重建 ord。
 * 仅在墓碑过多或探测环满时调用；malloc 暂存失败则放弃重建并返回 0
 * （正确性仍由墓碑探测保证，只是链可能变长；正常环境不会走到）。 */
static int xl_rebuild(xlt_t *t) {
    int alive = t->n;
    xlent_t *keep = NULL;
    if (alive > 0) {
        keep = (xlent_t *)malloc((size_t)alive * sizeof(xlent_t));
        if (keep == NULL)
            return 0;
        int k = 0;
        for (int i = 0; i < XL_CAP; i++) {
            if (t->e[i].state == XL_SLOT_ALIVE)
                keep[k++] = t->e[i];
        }
    }

    memset(t->e, 0, sizeof(t->e));
    t->ndead = 0;
    t->n = 0;

    for (int k = 0; k < alive; k++) {
        const xlent_t *src = &keep[k];
        size_t i = (size_t)src->hash & XL_MASK;
        while (t->e[i].state != XL_SLOT_EMPTY)
            i = (i + 1) & XL_MASK;
        xlent_t *dst = &t->e[i];
        *dst = *src;
        dst->state = XL_SLOT_ALIVE;
        t->ord[t->n++] = (int)i;
    }
    free(keep);
    return 1;
}

void xl_init(xlt_t *t) {
    if (t == NULL)
        return;
    memset(t, 0, sizeof(*t)); /* 全部槽 state=EMPTY，n=ndead=0 */
}

int xl_add(xlt_t *t, const char *name) {
    if (t == NULL)
        return 0;
    int len = xl_name_len(name);
    if (len == 0)
        return 0;

    uint64_t h = xl_hash(name, len);
    size_t i = (size_t)h & XL_MASK;
    int tomb = -1; /* 探测途中遇到的第一个墓碑，可复用 */

    for (int probe = 0; probe < XL_CAP; probe++) {
        xlent_t *e = &t->e[i];
        if (e->state == XL_SLOT_ALIVE) {
            if (e->hash == h && strcmp(e->name, name) == 0)
                return 1; /* 同名重复加入：幂等成功，不产生第二条 */
        } else if (e->state == XL_SLOT_DEAD) {
            if (tomb < 0)
                tomb = (int)i;
        } else { /* XL_SLOT_EMPTY */
            int slot = (tomb >= 0) ? tomb : (int)i;
            if (tomb >= 0)
                t->ndead--;
            xlent_t *ne = &t->e[slot];
            ne->name[0] = '\0';
            memcpy(ne->name, name, (size_t)len + 1u);
            ne->hash = h;
            ne->state = XL_SLOT_ALIVE;
            ne->len = len;
            t->ord[t->n++] = slot;
            return 1;
        }
        i = (i + 1) & XL_MASK;
    }

    /* 环上没有空槽：存活+墓碑占满。规格内最多 10000 个不同名字，
     * 远小于 XL_CAP；先重建清掉墓碑再重试一次。表本身已满或重建
     * 无法分配暂存时返回失败。 */
    if (t->n >= XL_CAP)
        return 0;
    if (!xl_rebuild(t))
        return 0;
    return xl_add(t, name);
}

int xl_find(const xlt_t *t, const char *name) {
    if (t == NULL)
        return 0;
    int len = xl_name_len(name);
    if (len == 0)
        return 0;
    uint64_t h = xl_hash(name, len);
    return xl_find_slot(t, h, name) >= 0 ? 1 : 0;
}

int xl_has(const xlt_t *t, const char *name) {
    return xl_find(t, name);
}

const char *xl_lookup(const xlt_t *t, const char *name) {
    if (t == NULL)
        return NULL;
    int len = xl_name_len(name);
    if (len == 0)
        return NULL;
    uint64_t h = xl_hash(name, len);
    int slot = xl_find_slot(t, h, name);
    return slot >= 0 ? t->e[slot].name : NULL;
}

int xl_get(const xlt_t *t, const char *name, char *buf, size_t cap) {
    const char *hit = xl_lookup(t, name);
    if (hit == NULL || buf == NULL)
        return 0;
    size_t len = strlen(hit);
    if (cap < len + 1u)
        return 0;
    memcpy(buf, hit, len + 1u);
    return 1;
}

int xl_del(xlt_t *t, const char *name) {
    if (t == NULL)
        return 0;
    int len = xl_name_len(name);
    if (len == 0)
        return 0;
    uint64_t h = xl_hash(name, len);
    int slot = xl_find_slot(t, h, name);
    if (slot < 0)
        return 0;

    /* 标记墓碑；散列槽位不移动，因此其它探测链上的名字仍可查到。 */
    t->e[slot].state = XL_SLOT_DEAD;
    t->ndead++;

    /* 从紧凑清单 ord 中摘除该槽号（swap-remove，顺序无关集合语义）。 */
    for (int k = 0; k < t->n; k++) {
        if (t->ord[k] == slot) {
            t->ord[k] = t->ord[t->n - 1];
            t->n--;
            break;
        }
    }

    /* 墓碑过多时重建，保持探测链短、列表紧凑。 */
    if (t->ndead >= XL_DEAD_REBUILD)
        xl_rebuild(t);
    return 1;
}

int xl_remove(xlt_t *t, const char *name) {
    return xl_del(t, name);
}

int xl_delete(xlt_t *t, const char *name) {
    return xl_del(t, name);
}

int xl_count(const xlt_t *t) {
    return t == NULL ? 0 : t->n;
}

int xl_list(const xlt_t *t, char out[][XL_NAME_SIZE], int cap) {
    if (t == NULL || out == NULL || cap <= 0)
        return 0;
    int c = t->n;
    if (c > cap)
        c = cap; /* 与旧接口一致：cap 不足时只写出 cap 行 */

    for (int k = 0; k < c; k++) {
        const xlent_t *e = &t->e[t->ord[k]];
        /* len 为插入时记录的精确长度，拷贝含结尾 NUL 共 len+1 字节；
         * 每行宽度 XL_NAME_SIZE=65，而 len<=64，不会越界。 */
        memcpy(out[k], e->name, (size_t)e->len + 1u);
    }
    return c;
}
