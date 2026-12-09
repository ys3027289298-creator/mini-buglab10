#include <stdio.h>
#include <string.h>
#include "dentcache.h"
int main(void) {
    static dnt_t t;
    static char nm[40];
    char q[33];
    dn_init(&t);
    memset(nm, 'x', 32); nm[32] = 0;
    memcpy(q, nm, 33);
    dn_add(&t, nm, 9);
    printf("dentcache: 32-char lookup=%d (expect 9)\n", dn_lookup(&t, q));
    return 0;
}
