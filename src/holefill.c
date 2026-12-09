#include "holefill.h"
#include <limits.h>
#include <string.h>

/* [off, off+len) 与空洞 [hoff, hoff+hlen) 的交集；无交集返回 0。 */
static int hf_inter(long off, long len, long hoff, long hlen,
                    long *out_off, long *out_len) {
    long a = off > hoff ? off : hoff;
    long b = off + len < hoff + hlen ? off + len : hoff + hlen;
    if (a >= b) return 0;
    *out_off = a;
    *out_len = b - a;
    return 1;
}

void hf_init(hft_t *t) {
    t->n = 0;
    t->reads = 0;
    t->fills = 0;
    t->filled_bytes = 0;
    t->last_fill_bytes = 0;
    memset(t->log, 0, sizeof t->log);
    t->log_head = 0;
    t->log_total = 0;
}

int hf_add(hft_t *t, long off, long len) {
    if (off < 0 || len <= 0 || off > LONG_MAX - len) return 0;
    /* 空洞边界必须自洽：与已登记空洞重叠的区间拒绝登记，避免重复计账。 */
    for (int i = 0; i < t->n; i++)
        if (off < t->e[i].off + t->e[i].len && t->e[i].off < off + len) return 0;
    if (t->n >= HF) return 0;
    /* 按起点有序插入：填充时扫到第一个起点越过读区间的空洞即可停。 */
    int pos = t->n;
    while (pos > 0 && t->e[pos - 1].off > off) {
        t->e[pos] = t->e[pos - 1];
        pos--;
    }
    t->e[pos].off = off;
    t->e[pos].len = len;
    t->e[pos].filled = 0;
    t->n++;
    return 1;
}

/*
 * 补零核心。与 [off, off+len) 有交集的每个空洞：
 *   - 交集 [io, io+il) 就是补零区段，位置直接取自空洞本身；
 *   - 交集完整覆盖空洞时记 filled；
 *   - 记一条填充记录（填充表一行 + 填充日志一条）；
 *   - buf 非 NULL 时把该区段写成零，NULL 时只记账。
 * 返回被触及的空洞片段数，"*bytes" 累加本次补零字节数。
 */
static int hf_pour(hft_t *t, long off, long len, unsigned char *buf,
                   long *bytes) {
    int touched = 0;
    *bytes = 0;

    for (int i = 0; i < t->n; i++) {
        if (t->e[i].off >= off + len) break;   /* 空洞有序，后面不可能相交 */
        long io, il;
        if (!hf_inter(off, len, t->e[i].off, t->e[i].len, &io, &il)) continue;
        if (io == t->e[i].off && il == t->e[i].len) t->e[i].filled = 1;

        /* 填充记录：读区间、补零区段、字节数。 */
        hf_fillrec_t *r = &t->log[t->log_head];
        r->read_off = off;
        r->read_len = len;
        r->hole_off = io;
        r->hole_len = il;
        r->bytes = il;
        t->log_head = (t->log_head + 1) % HF_LOG;
        t->log_total++;

        if (buf) memset(buf + (io - off), 0, (size_t)il);
        *bytes += il;
        touched++;
    }
    return touched;
}

int hf_fill(hft_t *t, long off, long len) {
    long bytes;
    if (off < 0 || len <= 0 || off > LONG_MAX - len) {
        t->last_fill_bytes = 0;
        return 0;
    }
    int touched = hf_pour(t, off, len, NULL, &bytes);
    if (touched > 0) t->fills++;
    t->last_fill_bytes = bytes;
    t->filled_bytes += bytes;
    return touched;
}

long hf_read(hft_t *t, long off, void *buf, long len) {
    if (off < 0 || len < 0 || (len > 0 && buf == NULL) || off > LONG_MAX - len)
        return -1;
    if (len == 0) { t->last_fill_bytes = 0; return 0; }

    long bytes;
    int touched = hf_pour(t, off, len, (unsigned char *)buf, &bytes);
    if (touched > 0) t->fills++;
    t->reads++;
    t->last_fill_bytes = bytes;
    t->filled_bytes += bytes;
    return bytes;
}

int hf_is_hole(const hft_t *t, long off) {
    for (int i = 0; i < t->n; i++) {
        if (off < t->e[i].off) break;          /* 有序，后面起点更远 */
        if (off < t->e[i].off + t->e[i].len) return 1;
    }
    return 0;
}

int hf_holes(const hft_t *t) { return t->n; }

long hf_last_fill_bytes(const hft_t *t) { return t->last_fill_bytes; }

long hf_filled_bytes(const hft_t *t) { return t->filled_bytes; }

int hf_log_count(const hft_t *t) {
    return (int)(t->log_total < HF_LOG ? t->log_total : HF_LOG);
}

int hf_log_get(const hft_t *t, int i, hf_fillrec_t *out) {
    int cnt = hf_log_count(t);
    if (i < 0 || i >= cnt) return 0;
    int start = (t->log_total <= HF_LOG) ? 0 : t->log_head;
    *out = t->log[(start + i) % HF_LOG];
    return 1;
}
