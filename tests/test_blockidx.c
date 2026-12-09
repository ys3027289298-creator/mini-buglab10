#include <stdio.h>
#include "blockidx.h"
int main(void) {
    bitab_t t;
    bi_init(&t);
    bi_set(&t, 5, 100);
    t.e[0].used = 0;
    printf("blockidx: get5=%ld (expect -1, entry removed)\n", bi_get(&t, 5));
    return 0;
}
