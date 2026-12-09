#include "allocmap.h"
void am_init(am_t *m) { for (int i = 0; i < AM / 8; i++) m->bm[i] = 0; }
int am_alloc(am_t *m, int n) {
    for (int i = 0; i + n <= AM; i++) {
        int ok = 1;
        for (int k = 0; k < n; k++) if (m->bm[(i+k)/8] & (1u << ((i+k)%8))) { ok = 0; break; }
        if (ok) { for (int k = 0; k < n; k++) m->bm[(i+k)/8] |= (unsigned char)(1u << ((i+k)%8)); return i; }
    }
    return -1;
}
int am_free(am_t *m, int from, int n) {
    /* 释放不判越界，负起点写到前面 */
    for (int k = 0; k < n; k++) m->bm[(from+k)/8] &= (unsigned char)~(1u << ((from+k)%8));
    return 1;
}
int am_used(const am_t *m) {
    int s = 0;
    for (int i = 0; i < AM; i++) if (m->bm[i/8] & (1u << (i%8))) s++;
    return s;
}
