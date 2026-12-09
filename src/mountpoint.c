#include "mountpoint.h"
#include <string.h>

/* 匹配规则：挂载路径必须是查询路径的某个按分量对齐的前缀，
 * 即前缀结束处是路径结尾或 '/'。否则 "/mnt/a" 会把 "/mnt/ab"
 * 错认成自己。查找时从最长前缀往短逐级回退，第一个命中就是
 * 最长挂载前缀。 */

static unsigned long mp_hash(const char *s, int len) {
    unsigned long h = 1469598103934665603UL;
    for (int i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 1099511628211UL;
    }
    return h;
}

/* 精确查前 len 字节：返回项下标，找不到返回 -1。 */
static int mp_slot(const mpt_t *t, const char *s, int len) {
    int i = (int)(mp_hash(s, len) & (MP_BUCKET - 1));
    while (t->bk[i]) {
        int idx = t->bk[i] - 1;
        if (t->e[idx].len == len &&
            !memcmp(t->e[idx].path, s, (size_t)len))
            return idx;
        i = (i + 1) & (MP_BUCKET - 1);
    }
    return -1;
}

void mp_init(mpt_t *t) {
    t->n = 0;
    memset(t->bk, 0, sizeof(t->bk));
}

int mp_add(mpt_t *t, const char *path, int dev) {
    if (!t || !path) return 0;
    int len = (int)strlen(path);
    if (len < 1 || len > MP_PATH) return 0;
    /* 去掉尾部多余的 '/'，根路径 "/" 保留 */
    while (len > 1 && path[len - 1] == '/') len--;

    int idx = mp_slot(t, path, len);
    if (idx >= 0) { /* 同一路径重复挂载：更新设备号 */
        t->e[idx].dev = dev;
        return 1;
    }
    if (t->n >= MP) return 0;

    mpent_t *e = &t->e[t->n];
    memcpy(e->path, path, (size_t)len);
    e->path[len] = '\0'; /* 必须补结尾，32 字符路径不再越界 */
    e->len = len;
    e->dev = dev;

    int i = (int)(mp_hash(path, len) & (MP_BUCKET - 1));
    while (t->bk[i]) i = (i + 1) & (MP_BUCKET - 1);
    t->bk[i] = t->n + 1;
    t->n++;
    return 1;
}

int mp_find(const mpt_t *t, const char *path) {
    if (!t || !path) return -1;
    int len = (int)strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;

    int cur = len;
    while (cur > 0) {
        /* 比 MP_PATH 长的前缀不可能有挂载项，直接跳到分量边界 */
        if (cur <= MP_PATH) {
            int idx = mp_slot(t, path, cur);
            if (idx >= 0) return t->e[idx].dev;
        }
        if (cur == 1) break; /* 已试过根挂载 "/" */
        int i = cur - 1;
        while (i > 0 && path[i] != '/') i--;
        if (i == 0) {
            if (path[0] != '/') return -1;
            cur = 1; /* 回退到根挂载 "/" */
        } else {
            cur = i; /* 回退到上一级目录（不含尾部 '/'） */
        }
    }
    return -1;
}
