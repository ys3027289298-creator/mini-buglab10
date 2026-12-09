#include <stdio.h>
#include "readrepair.h"
int main(void) {
    rr_t r;
    rr_init(&r, 2);
    r.bad = 1;
    printf("readrepair: read=%d (expect 1 after repair)\n", rr_read(&r));
    for (int i = 0; i < 5; i++) rr_repair(&r);
    printf("readrepair: repaired=%d copies=%d (copies only 2)\n", r.repaired, r.copies);
    return 0;
}
