#include <stdio.h>
#include "bufpin.h"
int main(void) {
    bpt_t t;
    bp_init(&t);
    bp_pin(&t, 2);
    printf("bufpin: evicted=%d (buffer 2 is pinned)\n", bp_evict(&t));
    return 0;
}
