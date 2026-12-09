#include <stdio.h>
#include "refwalk.h"
int main(void) {
    rwt_t t;
    rw_init(&t);
    rw_link(&t, 1, 2);
    rw_link(&t, 2, 3);
    printf("refwalk: 1->3 reachable=%d (expect 1)\n", rw_reachable(&t, 1, 3));
    return 0;
}
