#include <stdio.h>
#include "pagefault.h"
int main(void) {
    pft_t t;
    pf_init(&t);
    pf_map(&t, 4096);
    printf("pagefault: same page at 5000 present=%d (expect 1)\n", pf_present(&t, 5000));
    return 0;
}
