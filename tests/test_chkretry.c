#include <stdio.h>
#include "chkretry.h"
int main(void) {
    cr_t c;
    cr_init(&c, 3);
    c.bad = 1;
    cr_read(&c);
    printf("chkretry: tries=%d max=3 (expect 3)\n", cr_tries(&c));
    return 0;
}
