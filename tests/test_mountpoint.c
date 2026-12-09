#include <stdio.h>
#include <string.h>
#include "mountpoint.h"
int main(void) {
    static mpt_t t;
    static char lp[40];
    char q[33];
    mp_init(&t);
    memset(lp, 'a', 32); lp[32] = 0;
    memcpy(q, lp, 33);
    mp_add(&t, lp, 5);
    printf("mountpoint: 32-char path find=%d (expect 5)\n", mp_find(&t, q));
    return 0;
}
