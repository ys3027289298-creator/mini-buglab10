#include <stdio.h>
#include "allocmap.h"
int main(void) {
    am_t m;
    am_init(&m);
    int a = am_alloc(&m, 8);
    printf("allocmap: alloc at %d used=%d\n", a, am_used(&m));
    am_free(&m, -4, 8);
    printf("allocmap: free from -4 used=%d\n", am_used(&m));
    return 0;
}
