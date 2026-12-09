#include <stdio.h>
#include "inodetable.h"
int main(void) {
    static itt_t t;
    long sz = 0;
    it_init(&t);
    int a = it_alloc(&t);
    printf("inodetable: no=%d ok=%d\n", a, it_size(&t, a, &sz));
    printf("inodetable: no=40 ok=%d (out of range)\n", it_size(&t, 40, &sz));
    return 0;
}
