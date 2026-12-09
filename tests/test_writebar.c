#include <stdio.h>
#include "writebar.h"
int main(void) {
    wb_t w;
    wb_init(&w);
    wb_write(&w, 10);
    wb_write(&w, 20);
    printf("writebar: barrier=%d pending=%d (should wait for 20)\n", wb_barrier(&w), w.pending);
    return 0;
}
