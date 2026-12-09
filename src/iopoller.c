#include "iopoller.h"
void ip_init(ipt_t *t) { t->n = 0; }
int ip_add(ipt_t *t, int fd) {
    if (t->n >= IP) return 0;
    t->e[t->n].fd = fd; t->e[t->n].ready = 1; t->e[t->n].used = 1; t->n++;
    return 1;
}
int ip_poll(ipt_t *t, int *fds, int cap) {
    int c = 0;
    /* 取完之后不清就绪位，同一个 fd 每次轮询都出来 */
    for (int i = 0; i < t->n && c < cap; i++) if (t->e[i].used && t->e[i].ready) fds[c++] = t->e[i].fd;
    return c;
}
