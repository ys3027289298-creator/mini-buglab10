#include <string.h>
#include "iopoller.h"

/* 容量上限的编译期检查：-DIP=<n> 改默认容量时超出上限要直接编译失败。 */
typedef char ip_cap_fits[(IP >= 1 && IP <= IP_MAX) ? 1 : -1];

#define IP_HSIZE (2 * IP_MAX)

static unsigned ip_hash(int fd) {
    unsigned x = (unsigned)fd;
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

static int ip_lookup(const ipt_t *t, int fd) {
    unsigned h = ip_hash(fd) % IP_HSIZE;
    for (;;) {
        int s = t->hidx[h];
        if (s == 0) return -1;
        if (t->e[s - 1].fd == fd) return s - 1;
        h = (h + 1) % IP_HSIZE;
    }
}

static void ip_insert(ipt_t *t, int fd, int slot) {
    unsigned h = ip_hash(fd) % IP_HSIZE;
    while (t->hidx[h] != 0) {
        if (t->e[t->hidx[h] - 1].fd == fd) return;
        h = (h + 1) % IP_HSIZE;
    }
    t->hidx[h] = slot + 1;
}

/* 入队只在描述符从未就绪变为就绪时发生，因此队列里不会有重复条目。 */
static void ip_enqueue(ipt_t *t, int slot) {
    t->ring[t->rt % IP_MAX] = slot;
    t->rt++;
    t->nready++;
}

void ip_init(ipt_t *t) {
    memset(t->hidx, 0, sizeof t->hidx);
    t->n = 0;
    t->limit = IP;
    t->rh = t->rt = 0;
    t->nready = 0;
}

int ip_setcap(ipt_t *t, int limit) {
    if (limit < 1 || limit > IP_MAX || limit < t->n) return 0;
    t->limit = limit;
    return 1;
}

int ip_add(ipt_t *t, int fd) {
    int slot = ip_lookup(t, fd);
    if (slot >= 0) {
        /* 同一描述符重复注册视为又就绪了一次；已就绪则不再重复入队。 */
        if (!t->e[slot].ready) {
            t->e[slot].ready = 1;
            ip_enqueue(t, slot);
        }
        return 1;
    }
    if (t->n >= t->limit) return 0;
    slot = t->n++;
    t->e[slot].fd = fd;
    t->e[slot].ready = 1;
    t->e[slot].used = 1;
    ip_insert(t, fd, slot);
    ip_enqueue(t, slot);
    return 1;
}

int ip_arm(ipt_t *t, int fd) {
    int slot = ip_lookup(t, fd);
    if (slot < 0 || t->e[slot].ready) return 0;
    t->e[slot].ready = 1;
    ip_enqueue(t, slot);
    return 1;
}

int ip_poll(ipt_t *t, int *fds, int cap) {
    int c = 0;
    /* 每交付一条就清掉就绪位、就绪计数减一，同一条不会再回到队列。 */
    while (c < cap && t->nready > 0) {
        int slot = t->ring[t->rh % IP_MAX];
        t->rh++;
        t->e[slot].ready = 0;
        t->nready--;
        fds[c++] = t->e[slot].fd;
    }
    return c;
}

int ip_ready_count(const ipt_t *t) { return t->nready; }

int ip_is_ready(const ipt_t *t, int fd) {
    int slot = ip_lookup(t, fd);
    return slot >= 0 && t->e[slot].ready;
}
