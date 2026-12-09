#include <stdio.h>
#include "sparse.h"
int main(void) {
    sp_t f;
    sp_init(&f);
    sp_write(&f, 0, 100);
    sp_write(&f, 1000000, 100);
    printf("sparse: size=%ld alloc=%ld blocks=%ld (expect 2 blocks)\n",
           f.size, f.alloc, sp_alloc_blocks(&f, 4096));
    return 0;
}
