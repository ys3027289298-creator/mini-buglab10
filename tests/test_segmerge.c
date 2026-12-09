#include <stdio.h>
#include "segmerge.h"
int main(void) {
    sgt_t t;
    sg_init(&t);
    sg_add(&t, 0, 100);
    sg_add(&t, 100, 100);
    printf("segmerge: merged=%d (adjacent segs should merge)\n", sg_merge(&t));
    return 0;
}
