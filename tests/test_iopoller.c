#include <stdio.h>
#include "iopoller.h"
int main(void) {
    ipt_t t;
    int fds[4];
    ip_init(&t);
    ip_add(&t, 3);
    printf("iopoller: round1=%d round2=%d (expect 1 then 0)\n", ip_poll(&t, fds, 4), ip_poll(&t, fds, 4));
    return 0;
}
