#include <stdio.h>
#include "holefill.h"
int main(void) {
    hft_t t;
    hf_init(&t);
    hf_add(&t, 100, 200);
    printf("holefill: partial fill=%d (expect 1)\n", hf_fill(&t, 0, 200));
    return 0;
}
