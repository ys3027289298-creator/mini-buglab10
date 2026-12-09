#include "allocmap.h"

void am_init(am_t *m) { for (size_t i = 0; i < sizeof(m->bm); i++) m->bm[i] = 0; }

int am_alloc(am_t *m, int n) {
    for (int i = 0; i + n <= AM; i++) {
        int ok = 1;
        for (int k = 0; k < n; k++) if (m->bm[(i+k)/8] & (1u << ((i+k)%8))) { ok = 0; break; }
        if (ok) { for (int k = 0; k < n; k++) m->bm[(i+k)/8] |= (unsigned char)(1u << ((i+k)%8)); return i; }
    }
    return -1;
}

/* 低 k 位为 1 的掩码，k 取 0..8，全程无移位次数为 0/负的未定义行为 */
static inline unsigned char am_low_mask(int k) {
    return k <= 0 ? 0 : (unsigned char)(0xFFu >> (8 - k));
}
static inline unsigned char am_high_mask(int k) {
    return k >= 8 ? 0xFF : (unsigned char)(0xFFu << k);
}

int am_free(am_t *m, int from, int n) {
    /* 起点为负、长度为负、区间越过位图末尾一律拒绝；用 long long 防 from+n 溢出 */
    if (from < 0 || n < 0 || (long long)from + n > AM) return 0;
    if (n == 0) return 1;

    int end = from + n;
    int first_byte = from / 8;
    int last_byte = (end - 1) / 8;

    if (first_byte == last_byte) {
        /* 同一字节：保留区间外的位 */
        m->bm[first_byte] &= (unsigned char)~(am_low_mask(end - first_byte * 8)
                                              & am_high_mask(from & 7));
        return 1;
    }

    /* 首字节：清 from 之后的高位；末字节：清 end 之前的低位；中间整字节清零 */
    m->bm[first_byte] &= am_low_mask(from & 7);
    for (int b = first_byte + 1; b < last_byte; b++) m->bm[b] = 0;
    int tail = end & 7;
    m->bm[last_byte] &= tail ? am_high_mask(tail) : 0;
    return 1;
}

int am_used(const am_t *m) {
    int s = 0;
    for (int i = 0; i < AM; i++) if (m->bm[i/8] & (1u << (i%8))) s++;
    return s;
}
