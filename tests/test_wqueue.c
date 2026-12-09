#include <stdio.h>
#include "wqueue.h"
int main(void) {
    wqt_t t;
    wq_init(&t);
    wq_add(&t, 100, 8);
    wq_add(&t, 100, 8);
    printf("wqueue: merged=%d (two writes to same sector)\n", wq_merge(&t));
    return 0;
}
