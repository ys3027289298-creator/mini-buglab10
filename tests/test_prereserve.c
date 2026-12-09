#include <stdio.h>
#include "prereserve.h"
int main(void) {
    pr_t r;
    pr_init(&r);
    pr_reserve(&r, 10, 100);
    pr_commit(&r, 10);
    printf("prereserve: reserved=%d committed=%d (expect 0 and 10)\n", r.reserved, r.committed);
    return 0;
}
