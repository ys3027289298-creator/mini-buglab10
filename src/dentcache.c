#include "dentcache.h"

#include <string.h>

/* 快速且分布良好的 32 位哈希。
 * 按 8 字节字吸收名字（64 字符最多 8 条乘法依赖链），尾部不足 8 字节
 * 打包成一个字；最后用 splitmix 风格 finalizer 打散低比特（取槽用）。
 * 正确性不依赖哈希质量：同标签槽位仍要过 len + 完整 memcmp。 */
static inline uint32_t dn_hash32(const char *s, uint32_t n) {
    uint64_t h = 0x9e3779b97f4a7c15ULL ^ (uint64_t)n;
    uint32_t i = 0;

    while (i + 8u <= n) {
        uint64_t w;
        memcpy(&w, s + i, sizeof(w)); /* 非对齐安全（memcpy） */
        h ^= w;
        h *= 0x9e3779b97f4a7c15ULL;
        i += 8u;
    }
    if (i < n) {
        uint64_t w = 0;
        for (uint32_t j = 0; i + j < n; ++j)
            w |= (uint64_t)(unsigned char)s[i + j] << (8u * j);
        h ^= w;
        h *= 0x9e3779b97f4a7c15ULL;
    }

    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return (uint32_t)h ^ (uint32_t)(h >> 32);
}

/* 目标名字是否与槽 idx 完全一致：标签 -> 长度 -> 完整字节。 */
static inline int dn_name_eq(const dnt_t *t, uint32_t idx,
                             uint32_t tag, uint16_t len, const char *name) {
    const dn_slot_t *e = &t->s[idx];
    return e->used && e->tag == tag && e->len == len &&
           memcmp(t->name[idx], name, len) == 0;
}

/* 探测目标名字所在槽位；返回槽下标，未命中（遇到空槽或探完）返回 DN_CAP。 */
static inline uint32_t dn_probe(const dnt_t *t, const char *name, uint32_t tag, uint16_t len) {
    uint32_t idx = tag & DN_MASK;
    for (uint32_t step = 0; step < DN_CAP; ++step) {
        if (!t->s[idx].used) return DN_CAP;
        if (dn_name_eq(t, idx, tag, len, name)) return idx;
        idx = (idx + 1u) & DN_MASK;
    }
    return DN_CAP;
}

void dn_init(dnt_t *t) {
    if (t == NULL) return;
    memset(t, 0, sizeof(*t));
}

int dn_add(dnt_t *t, const char *name, int ino) {
    if (t == NULL || name == NULL) return 0;

    size_t slen = strlen(name);
    /* 契约只承诺 1..64；拒绝空名与超长名，从根上杜绝截断式存储。 */
    if (slen == 0 || slen > DN_NAME_MAX) return 0;

    uint16_t len = (uint16_t)slen;
    uint32_t tag = dn_hash32(name, (uint32_t)len);
    uint32_t idx = tag & DN_MASK;

    /* 线性探测：同名已存在则幂等返回（保留首次节点号，不新增、不覆盖）；
     * 遇到第一个空槽即插入。表无删除，空槽即探测终止点。 */
    for (uint32_t step = 0; step < DN_CAP; ++step) {
        dn_slot_t *e = &t->s[idx];

        if (!e->used) {
            e->tag = tag;
            e->ino = ino;
            e->hits = 0;
            e->len = len;
            e->used = 1;
            memcpy(t->name[idx], name, len);
            t->name[idx][len] = '\0'; /* 64 字符时写在 name[64]，恰好是数组末位 */
            ++t->count;
            return 1;
        }

        if (dn_name_eq(t, idx, tag, len, name)) {
            /* 同一个名字加两次：还是同一个条目、同一个号。 */
            return 1;
        }

        idx = (idx + 1u) & DN_MASK;
    }

    return 0; /* 表满：DN_CAP=32768，一万个名字远不会触达 */
}

int dn_lookup(const dnt_t *t, const char *name) {
    if (t == NULL || name == NULL) return -1;
    size_t slen = strlen(name);
    if (slen > DN_NAME_MAX) return -1;

    uint16_t len = (uint16_t)slen;
    uint32_t tag = dn_hash32(name, (uint32_t)len);
    uint32_t idx = dn_probe(t, name, tag, len);
    return idx == DN_CAP ? -1 : t->s[idx].ino;
}

int dn_lookup_counted(dnt_t *t, const char *name) {
    if (t == NULL || name == NULL) return -1;

    size_t slen = strlen(name);
    ++t->lookups;
    if (slen > DN_NAME_MAX) {
        ++t->misses;
        return -1;
    }

    uint16_t len = (uint16_t)slen;
    uint32_t tag = dn_hash32(name, (uint32_t)len);
    uint32_t idx = dn_probe(t, name, tag, len);
    if (idx == DN_CAP) {
        ++t->misses;
        return -1;
    }

    ++t->s[idx].hits; /* 每条目命中次数，供接口/前端展示 */
    return t->s[idx].ino;
}

uint32_t dn_hit_count(const dnt_t *t, const char *name) {
    if (t == NULL || name == NULL) return 0;
    size_t slen = strlen(name);
    if (slen > DN_NAME_MAX) return 0;

    uint16_t len = (uint16_t)slen;
    uint32_t tag = dn_hash32(name, (uint32_t)len);
    uint32_t idx = dn_probe(t, name, tag, len);
    return idx == DN_CAP ? 0 : t->s[idx].hits;
}

void dn_stats(const dnt_t *t, uint32_t *entries, uint64_t *lookups, uint64_t *misses) {
    if (t == NULL) return;
    if (entries != NULL) entries[0] = t->count;
    if (lookups != NULL) lookups[0] = t->lookups;
    if (misses != NULL) misses[0] = t->misses;
}
