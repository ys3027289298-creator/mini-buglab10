#include <stdio.h>
#include "fiemap.h"
int main(void) {
    fmt_t t;
    fm_init(&t);
    fm_add(&t, 0, 100, 10);
    fm_add(&t, 100, 100, 20);
    printf("fiemap: off=100 -> %d (expect 20)\n", fm_lookup(&t, 100));
    return 0;
}
