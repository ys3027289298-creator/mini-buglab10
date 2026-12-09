#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "holefill.h"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SANITIZED 1
#endif
#endif
#ifndef SANITIZED
#define SANITIZED 0
#endif

/* 基准迭代次数：消毒器构建单次开销大，用较少回合即可判断有界。 */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define BENCH_ITERS 100
#else
#define BENCH_ITERS 200000
#endif

static int fails;
#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } \
} while (0)

enum { PAGES = 4096, PAGE = 512 };

/* 一个读缓冲，PAGES*PAGE 字节；空洞期望为 0，其余期望为写入的旧内容。 */
static unsigned char *buf;

static void reset(void) {
    memset(buf, 0x5A, (size_t)PAGES * PAGE);  /* 缓冲里的“旧内容” */
}


/* 指标 1-4：完全覆盖 / 部分重叠都补；位置相符；补完读到零。 */
static void test_cover_and_overlap(void) {
    hft_t t;

    /* 完全覆盖 */
    hf_init(&t);
    CHECK(hf_add(&t, 100, 200) == 1, "add hole");
    reset();
    CHECK(hf_read(&t, 0, buf, 400) == 200, "full cover fills 200 bytes");
    for (int i = 100; i < 300; i++) CHECK(buf[i] == 0, "full cover byte %d zero", i);
    for (int i = 0; i < 100; i++) CHECK(buf[i] == 0x5A, "full cover keeps prefix %d", i);
    for (int i = 300; i < 400; i++) CHECK(buf[i] == 0x5A, "full cover keeps suffix %d", i);

    /* 物理上压住左边界（区间起点在读区间内） */
    hf_init(&t);
    hf_add(&t, 100, 200);
    reset();
    CHECK(hf_read(&t, 0, buf, 200) == 100, "left-partial fills 100 bytes");
    for (int i = 100; i < 200; i++) CHECK(buf[i] == 0, "left-partial zero at %d", i);
    for (int i = 200; i < 400; i++) CHECK(buf[i] == 0x5A, "left-partial leaves old at %d", i);

    /* 压住右边界 */
    hf_init(&t);
    hf_add(&t, 100, 200);
    reset();
    CHECK(hf_read(&t, 200, buf, 300) == 100, "right-partial fills 100 bytes");
    for (int i = 0; i < 100; i++) CHECK(buf[i] == 0, "right-partial zero at read+%d", i);
    for (int i = 100; i < 400; i++) CHECK(buf[i] == 0x5A, "right-partial leaves old at read+%d", i);

    /* 读区间落在空洞中间：整段补零 */
    hf_init(&t);
    hf_add(&t, 100, 200);
    reset();
    CHECK(hf_read(&t, 150, buf, 100) == 100, "inside-hole read fills whole span");
    for (int i = 0; i < 100; i++) CHECK(buf[i] == 0, "inside-hole zero at %d", i);

    /* 一次读跨两个空洞：两个都补，中间内容保持旧值 */
    hf_init(&t);
    hf_add(&t, 100, 200);
    hf_add(&t, 500, 100);
    reset();
    CHECK(hf_read(&t, 0, buf, 700) == 300, "two holes fill 300 bytes");
    for (int i = 0; i < 100; i++) CHECK(buf[i] == 0x5A, "two holes keep before-first %d", i);
    for (int i = 100; i < 300; i++) CHECK(buf[i] == 0, "two holes first zero %d", i);
    for (int i = 300; i < 500; i++) CHECK(buf[i] == 0x5A, "two holes keep middle %d", i);
    for (int i = 500; i < 600; i++) CHECK(buf[i] == 0, "two holes second zero %d", i);
    for (int i = 600; i < 700; i++) CHECK(buf[i] == 0x5A, "two holes keep after %d", i);

    /* 两个空洞一左一右各被压住一段：仍补到正确位置 */
    hf_init(&t);
    hf_add(&t, 100, 200);
    hf_add(&t, 500, 100);
    reset();
    CHECK(hf_read(&t, 0, buf, 550) == 250, "partial two holes fills 250 bytes");
    for (int i = 100; i < 300; i++) CHECK(buf[i] == 0, "partial two holes first zero %d", i);
    for (int i = 500; i < 550; i++) CHECK(buf[i] == 0, "partial two holes second zero %d", i);

    /* 读区间完全在空洞外：一个字节都不补 */
    hf_init(&t);
    hf_add(&t, 100, 200);
    reset();
    CHECK(hf_read(&t, 0, buf, 100) == 0, "read before hole fills nothing");
    for (int i = 0; i < 100; i++) CHECK(buf[i] == 0x5A, "read before hole keeps old %d", i);
}

/* 指标 2/3：填充表记录与填充日志和实际补零位置一致。 */
static void test_fill_records(void) {
    hft_t t;
    hf_fillrec_t rec;
    hf_init(&t);
    hf_add(&t, 100, 200);
    hf_add(&t, 500, 100);

    CHECK(hf_fill(&t, 0, 200) == 1, "explicit partial fill touches 1 hole");
    CHECK(hf_last_fill_bytes(&t) == 100, "explicit partial fill records 100 bytes");
    CHECK(hf_filled_bytes(&t) == 100, "explicit partial fill accumulates 100 bytes");
    CHECK(hf_log_count(&t) == 1, "one fill log record");
    CHECK(hf_log_get(&t, 0, &rec) == 1, "read fill log record");
    CHECK(rec.read_off == 0 && rec.read_len == 200, "record read range");
    CHECK(rec.hole_off == 100 && rec.hole_len == 100, "record filled segment");
    CHECK(rec.bytes == 100, "record byte count");

    /* 填充只记账，不改空洞索引：后面的读仍然补零。 */
    reset();
    CHECK(hf_read(&t, 100, buf, 200) == 200, "fill did not remove the hole");
    for (int i = 0; i < 200; i++) CHECK(buf[i] == 0, "after fill read still zero %d", i);
}

/* 指标 5：补一次不超过 100ns。
 * 算法每段都是定长 O(HF) 扫描、不做数据搬运；这里用发布构建（-O2，无
 * 消毒器）测，消毒器构建只验有界（插桩会放大一个数量级）。 */
static void test_latency(void) {
    hft_t t;
    enum { N = HF };
    hf_init(&t);
    /* 空洞铺满整个地址空间，最坏情况：每次填充都要扫满填充表。 */
    for (int i = 0; i < N; i++) hf_add(&t, (long)i * 4096, 4096);

    static unsigned char page[PAGE];
    const int REPS = BENCH_ITERS;
    struct timespec a, b;
    volatile long sink = 0;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int r = 0; r < REPS; r++) sink += hf_fill(&t, 0, (long)N * 4096);
    clock_gettime(CLOCK_MONOTONIC, &b);
    double ns = (b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec);
    double per = ns / (double)REPS;
    printf("holefill: avg full-table fill %.1f ns over %d calls%s\n",
           per, REPS, SANITIZED ? " (sanitizer build, 100ns limit not enforced)" : "");
    if (!SANITIZED)
        CHECK(per < 100.0, "single fill %.1f ns exceeds 100 ns", per);

    /* 单页读路径（填充表满）也应低于 100ns。 */
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int r = 0; r < REPS; r++) {
        memset(page, 0x5A, sizeof page);
        sink += hf_read(&t, 0, page, PAGE);
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    ns = (b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec);
    per = ns / (double)REPS;
    printf("holefill: avg page read %.1f ns over %d reads\n", per, REPS);
    if (!SANITIZED)
        CHECK(per < 100.0, "single page read %.1f ns exceeds 100 ns", per);
    if (sink == 0x5A) puts("");   /* 防止整个基准被优化掉 */
}

/* 指标 6：一万次读之后，没有一次读到旧内容。 */
static void test_10k_reads(void) {
    hft_t t;
    enum { NH = 8, NREAD = 10000 };
    hf_init(&t);
    for (int i = 0; i < NH; i++) hf_add(&t, 100 + (long)i * 600, 200);

    unsigned rng = 12345;
    int dirty = 0;
    for (int r = 0; r < NREAD; r++) {
        rng = rng * 1103515245u + 12345u;
        long off = (long)((rng >> 16) % 6000);
        long len = 1 + (long)((rng >> 8) % 1000);
        memset(buf, 0x5A, (size_t)len);
        long filled = hf_read(&t, off, buf, len);
        CHECK(filled >= 0, "read returned %ld", filled);
        /* 逐字节：空洞内必须为零，之外必须保持旧内容。 */
        for (long i = 0; i < len; i++) {
            int hole = hf_is_hole(&t, off + i);
            if (hole && buf[i] != 0) dirty++;
            if (!hole && buf[i] != 0x5A) dirty++;
        }
    }
    CHECK(dirty == 0, "10000 reads: %d dirty bytes, want 0", dirty);
    printf("10000 reads: dirty=%d\n", dirty);
}

/* 指标 7：空洞长度 1B -> 1MiB 每档满足 1-4。 */
static void test_hole_len_sweep(void) {
    static const long lens[] = {
        1, 2, 8, 64, PAGE, 4096, 64 * 1024, 256 * 1024, 1024 * 1024
    };
    for (size_t k = 0; k < sizeof lens / sizeof *lens; k++) {
        long len = lens[k];
        /* 读区间 [0, 2len-1) 压住空洞 [len, 2len) 的后半段，末尾一字节留在空洞外。 */
        long hole_off = len;
        long read_off = 0;
        long read_len = 2 * len - 1;
        long want = len - 1;           /* 交集 [len, 2len-1) */

        hft_t t;
        hf_init(&t);
        CHECK(hf_add(&t, hole_off, len) == 1, "hole len=%ld add", len);
        memset(buf, 0x5A, (size_t)read_len);
        long got = hf_read(&t, read_off, buf, read_len);
        CHECK(got == want, "hole len=%ld partial fill %ld, want %ld", len, got, want);
        for (long i = 0; i < read_len; i++)
            CHECK(buf[i] == (i >= hole_off ? 0 : 0x5A),
                  "hole len=%ld byte %ld wrong", len, i);

        /* 读区间完全包住空洞：整段补零 */
        hft_t t2;
        hf_init(&t2);
        hf_add(&t2, hole_off, len);
        long rlen2 = len + 2;
        memset(buf, 0x5A, (size_t)rlen2);
        got = hf_read(&t2, hole_off - 1, buf, rlen2);
        CHECK(got == len, "hole len=%ld full cover %ld, want %ld", len, got, len);
        for (long i = 0; i < rlen2; i++)
            CHECK(buf[i] == (i >= 1 && i < 1 + len ? 0 : 0x5A),
                  "hole len=%ld full cover byte %ld wrong", len, i);

        /* 填充表记账与实际补零一致 */
        CHECK(hf_last_fill_bytes(&t2) == len, "hole len=%ld record bytes", len);
        CHECK(hf_fill(&t2, 0, hole_off + len) == 1,
              "hole len=%ld full fill touches the hole", len);

        /* 压住另一侧边界：读从空洞中间开始、越过空洞末尾。 */
        hft_t t3;
        hf_init(&t3);
        hf_add(&t3, hole_off, len);
        long rlen3 = len / 2 + 1 + len;
        memset(buf, 0x5A, (size_t)rlen3);
        got = hf_read(&t3, hole_off + len / 2, buf, rlen3);
        CHECK(got == len - len / 2, "hole len=%ld right-partial fills %ld, want %ld",
              len, got, len - len / 2);
        for (long i = 0; i < rlen3; i++)
            CHECK(buf[i] == (i < len - len / 2 ? 0 : 0x5A),
                  "hole len=%ld right-partial byte %ld wrong", len, i);
    }
}

/* 指标 8：读区间 1B -> 1MiB 每档满足前三条。 */
static void test_read_len_sweep(void) {
    static const long lens[] = {
        1, 2, 8, 64, PAGE, 4096, 64 * 1024, 256 * 1024, 1024 * 1024
    };
    for (size_t k = 0; k < sizeof lens / sizeof *lens; k++) {
        long len = lens[k];
        /* 空洞固定在中间，读区间从 0 开始，长度从 1 扫到覆盖空洞。 */
        hft_t t;
        hf_init(&t);
        long hole_off = 4096;
        long hole_len = 4096;
        CHECK(hf_add(&t, hole_off, hole_len) == 1, "hole add for read len=%ld", len);
        memset(buf, 0x5A, (size_t)len);
        long got = hf_read(&t, 0, buf, len);
        long want = 0;
        if (len > hole_off)
            want = (len - hole_off < hole_len ? len - hole_off : hole_len);
        CHECK(got == want, "read len=%ld fills %ld, want %ld", len, got, want);
        for (long i = 0; i < len; i++) {
            int in = i >= hole_off && i < hole_off + hole_len;
            CHECK(buf[i] == (in ? 0 : 0x5A),
                  "read len=%ld byte %ld wrong (in=%d)", len, i, in);
        }
        if (want > 0) {
            CHECK(hf_log_count(&t) >= 1, "read len=%ld logged", len);
            CHECK(hf_last_fill_bytes(&t) == want, "read len=%ld last fill bytes", len);
        }
    }
}

int main(void) {
    buf = malloc((size_t)PAGES * PAGE);
    if (!buf) { printf("holefill: out of memory\n"); return 1; }

    test_cover_and_overlap();
    test_fill_records();
    test_hole_len_sweep();
    test_read_len_sweep();
    test_10k_reads();
    test_latency();

    free(buf);
    if (fails) { printf("holefill: %d check(s) FAILED\n", fails); return 1; }
    printf("holefill: all checks passed\n");
    return 0;
}
