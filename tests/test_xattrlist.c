#include <stdio.h>
#include <string.h>
#include "xattrlist.h"
int main(void) {
    static xlt_t t;
    char out[8][16];
    xl_init(&t);
    xl_add(&t, "abc");
    xl_add(&t, "abc");
    printf("xattrlist: listed=%d (expect 1, duplicate)\n", xl_list(&t, out, 8));
    return 0;
}
