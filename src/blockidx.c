#include "blockidx.h"

#include <stdlib.h>

/* 混合哈希：splitmix64 终态混合。逻辑块号通常是连续小整数，
 * 仅取低 bit 做线性探测会让同簇过长，因此先做严格雪崩混合。 */
static inline uint64_t bi_hash(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static size_t bi_next_pow2(size_t x) {
    if (x <= 1) return 1;
    x--;
    x |= x >> 1;
    x |= x >> 2;
    x |= x >> 4;
    x |= x >> 8;
    x |= x >> 16;
#if SIZE_MAX > 0xffffffffu
    x |= x >> 32;
#endif
    return x + 1;
}

static void bi_clear_slots(bi_slot_t *s, size_t cap) {
    for (size_t i = 0; i < cap; i++) {
        s[i].key = BI_EMPTY_KEY;
        s[i].phys = -1;
    }
}

int bi_init_cap(bitab_t *t, size_t cap) {
    if (t == NULL) return 0;
    t->slots = NULL;
    t->cap = 0;
    t->mask = 0;
    t->n = 0;
    t->threshold = 0;

    size_t want = cap < BI_MIN_CAP ? BI_MIN_CAP : cap;
    size_t c = bi_next_pow2(want);
    bi_slot_t *s = (bi_slot_t *)malloc(c * sizeof(*s));
    if (s == NULL) return 0;
    bi_clear_slots(s, c);

    t->slots = s;
    t->cap = c;
    t->mask = c - 1;
    t->threshold = c * BI_LOAD_NUM / BI_LOAD_DEN;
    return 1;
}

void bi_init(bitab_t *t) {
    (void)bi_init_cap(t, BI_DEFAULT_CAP);
}

void bi_fini(bitab_t *t) {
    if (t == NULL) return;
    free(t->slots);
    t->slots = NULL;
    t->cap = t->mask = t->n = t->threshold = 0;
}

bitab_t *bi_create(size_t cap) {
    bitab_t *t = (bitab_t *)calloc(1, sizeof(*t));
    if (t == NULL) return NULL;
    if (!bi_init_cap(t, cap)) {
        free(t);
        return NULL;
    }
    return t;
}

void bi_destroy(bitab_t *t) {
    if (t == NULL) return;
    bi_fini(t);
    free(t);
}

size_t bi_count(const bitab_t *t) {
    return (t != NULL) ? t->n : 0;
}

size_t bi_slots(const bitab_t *t) {
    return (t != NULL) ? t->cap : 0;
}

/* 把一个已有的有效槽插入新表（扩容重哈希用），表内保证无重复键、
 * 且负载远低于阈值，必然能找到空槽。 */
static void bi_raw_insert(bitab_t *t, uint64_t key, long phys) {
    size_t i = bi_hash(key) & t->mask;
    while (t->slots[i].key != BI_EMPTY_KEY)
        i = (i + 1) & t->mask;
    t->slots[i].key = key;
    t->slots[i].phys = phys;
    t->n++;
}

static int bi_grow(bitab_t *t) {
    size_t newcap = t->cap << 1;
    if (newcap < t->cap) return 0; /* size_t 溢出，理论不可达 */

    bi_slot_t *ns = (bi_slot_t *)malloc(newcap * sizeof(*ns));
    if (ns == NULL) return 0;
    bi_clear_slots(ns, newcap);

    bitab_t nt;
    nt.slots = ns;
    nt.cap = newcap;
    nt.mask = newcap - 1;
    nt.n = 0;
    nt.threshold = newcap * BI_LOAD_NUM / BI_LOAD_DEN;

    bi_slot_t *os = t->slots;
    size_t oldcap = t->cap;
    for (size_t i = 0; i < oldcap; i++) {
        if (os[i].key != BI_EMPTY_KEY)
            bi_raw_insert(&nt, os[i].key, os[i].phys);
    }

    free(os);
    t->slots = ns;
    t->cap = newcap;
    t->mask = nt.mask;
    t->n = nt.n;
    t->threshold = nt.threshold;
    return 1;
}

int bi_set(bitab_t *t, long logic, long phys) {
    if (t == NULL || t->slots == NULL || logic < 0) return 0;
    uint64_t key = (uint64_t)logic;
    bi_slot_t *s = t->slots;
    size_t mask = t->mask;

    size_t i = bi_hash(key) & mask;
    while (s[i].key != BI_EMPTY_KEY) {
        if (s[i].key == key) {
            /* 同逻辑块重复写：只更新物理块号，位置不变。 */
            s[i].phys = phys;
            return 1;
        }
        i = (i + 1) & mask;
    }

    /* 新键：达到负载阈值先扩容，保证线性探测链始终很短。 */
    if (t->n >= t->threshold) {
        if (!bi_grow(t)) return 0;
        s = t->slots;
        mask = t->mask;
        i = bi_hash(key) & mask;
        while (s[i].key != BI_EMPTY_KEY)
            i = (i + 1) & mask;
    }

    s[i].key = key;
    s[i].phys = phys;
    t->n++;
    return 1;
}

long bi_get(const bitab_t *t, long logic) {
    if (t == NULL || t->slots == NULL || logic < 0) return -1;
    uint64_t key = (uint64_t)logic;
    const bi_slot_t *s = t->slots;
    size_t mask = t->mask;

    size_t i = bi_hash(key) & mask;
    for (;;) {
        uint64_t k = s[i].key;
        if (k == BI_EMPTY_KEY) return -1; /* 探测链结束：条目不存在 */
        if (k == key) return s[i].phys;
        i = (i + 1) & mask;
    }
}

int bi_del(bitab_t *t, long logic) {
    if (t == NULL || t->slots == NULL || logic < 0) return 0;
    uint64_t key = (uint64_t)logic;
    bi_slot_t *s = t->slots;
    size_t mask = t->mask;

    /* 1) 定位被删槽 d。 */
    size_t d = bi_hash(key) & mask;
    while (s[d].key != BI_EMPTY_KEY) {
        if (s[d].key == key)
            break;
        d = (d + 1) & mask;
    }
    if (s[d].key == BI_EMPTY_KEY) return 0; /* 不存在 */

    /* 2) 后向移位删除。
     * 先把 d 清空成洞；然后沿簇向后扫描。对游标 j 上的条目，设其
     * 主位置 h = hash(key_j)。若洞 hole 落在它的探测路径 [h, j]
     * （环上距离判据 dist(h,j) >= dist(hole,j)），就把 j 的条目
     * 前移到 hole，并把 j 变成新洞；否则该条目不经过洞，保持不动。
     * 扫描到簇尾的真空槽结束。全程无墓碑，被删 key/phys 立即清零，
     * 旧物理块号不可能再被任何查找返回。 */
    s[d].key = BI_EMPTY_KEY;
    s[d].phys = -1;
    size_t hole = d;

    size_t j = (d + 1) & mask;
    while (s[j].key != BI_EMPTY_KEY) {
        uint64_t h = bi_hash(s[j].key) & mask;
        size_t dist_hj = (j - h) & mask;
        size_t dist_hole_j = (j - hole) & mask;
        if (dist_hj >= dist_hole_j) {
            s[hole] = s[j];
            s[j].key = BI_EMPTY_KEY;
            s[j].phys = -1;
            hole = j;
        }
        j = (j + 1) & mask;
    }

    t->n--;
    return 1;
}

int bi_foreach(const bitab_t *t,
               int (*fn)(long logic, long phys, void *ctx),
               void *ctx) {
    if (t == NULL || t->slots == NULL || fn == NULL) return 0;
    int visited = 0;
    for (size_t i = 0; i < t->cap; i++) {
        if (t->slots[i].key != BI_EMPTY_KEY) {
            long logic = (long)t->slots[i].key;
            if (fn(logic, t->slots[i].phys, ctx))
                break;
            visited++;
        }
    }
    return visited;
}
