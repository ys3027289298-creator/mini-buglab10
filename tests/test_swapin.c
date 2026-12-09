#include <stdio.h>
#include "swapin.h"
int main(void) {
    sw_t s;
    sw_init(&s);
    sw_out(&s, 7);
    sw_in(&s);
    printf("swapin: inmem=%d slot=%d (slot should be cleared)\n", s.inmem, s.slot);
    return 0;
}
