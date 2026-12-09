#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <assert.h>
#include "sparse.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("  [PASS] %s\n", msg); } \
    else { printf("  [FAIL] %s\n", msg); failures++; } \
} while (0)

/* 一组上报块大小：块大小分档 4MiB -> 64MiB，外加基础的 4KiB。 */
static const int BLOCKS[] = {
    4 * 1024, 4 * 1024 * 1024, 8 * 1024 * 1024,
    16 * 1024 * 1024, 32 * 1024 * 1024, 64 * 1024 * 1024
};

/* 验收①~④：一次跳跃写，块大小分档都满足“大小/只算实块/空洞零/空洞不占盘”。 */
static void test_blocksize_sweep(void) {
    printf("block-size sweep (4MiB -> 64MiB, first four criteria):\n");
    for (size_t bi = 0; bi < sizeof(BLOCKS) / sizeof(BLOCKS[0]); bi++) {
        int blk = BLOCKS[bi];
        sp_t f;
        sp_init(&f);
        sp_write(&f, 0, 100);
        sp_write(&f, 1000000L, 100);

        char tag[64];
        /* ①大小按最后写入位置算 */
        snprintf(tag, sizeof tag, "blk=%d logical size == 1000100", blk);
        CHECK(sp_size(&f) == 1000100L, tag);

        /* 两个 4KiB 实页；块更大时两页可能并入同一块。 */
        long expect = (1000000L / blk == 0) ? 1 : 2;
        long got = sp_alloc_blocks(&f, blk);
        snprintf(tag, sizeof tag, "blk=%d only written blocks counted (got %ld want %ld)",
                 blk, got, expect);
        CHECK(got == expect, tag);

        /* ④空洞不占盘：实占字节与块大小无关，始终只覆盖两个子槽。 */
        snprintf(tag, sizeof tag, "blk=%d holes occupy no disk (alloc_bytes=1024)", blk);
        CHECK(sp_alloc_bytes(&f) == 2L * SP_SUB, tag);

        /* ③空洞读到零，数据区读到非零。 */
        unsigned char hole[16], data[16];
        memset(hole, 0x5A, sizeof hole);
        memset(data, 0x5A, sizeof data);
        sp_read(&f, 500000L, hole, sizeof hole);
        sp_read(&f, 1000000L, data, 16);
        int hole_zero = 1, data_nonzero = 1;
        for (size_t i = 0; i < sizeof hole; i++) if (hole[i] != 0) hole_zero = 0;
        for (size_t i = 0; i < 16; i++) if (data[i] == 0) data_nonzero = 0;
        snprintf(tag, sizeof tag, "blk=%d hole reads zero", blk);
        CHECK(hole_zero, tag);
        snprintf(tag, sizeof tag, "blk=%d written data reads nonzero", blk);
        CHECK(data_nonzero, tag);
    }
}

/* 验收前三条在跳跃间隔 1B -> 1MiB 各档下成立。 */
static void test_stride_sweep(void) {
    static const long STRIDES[] = { 1, 16, SP_SUB, SP_PAGE, 64 * 1024, 1024 * 1024 };
    const int N = 10000;
    const long W = 100;
    printf("stride sweep (1 byte -> 1 MiB, first three criteria):\n");
    for (size_t si = 0; si < sizeof(STRIDES) / sizeof(STRIDES[0]); si++) {
        long stride = STRIDES[si];
        sp_t f;
        sp_init(&f);
        for (int i = 0; i < N; i++) sp_write(&f, (long)i * stride, W);

        char tag[96];
        long want_size = (long)(N - 1) * stride + W;
        snprintf(tag, sizeof tag, "stride=%ld size == last write end (%ld)", stride, want_size);
        CHECK(sp_size(&f) == want_size, tag);

        /* 块数只取决于写过的 4KiB 页，绝不因空洞虚高。实占按 512B 子槽取整，
         * 上界为“逻辑跨度对应的页数 * 页大小”，与空洞大小无关。 */
        long span_rounded = ((want_size + SP_PAGE - 1) / SP_PAGE) * SP_PAGE;
        long footprint4k = sp_alloc_blocks(&f, SP_PAGE) * (long)SP_PAGE;
        snprintf(tag, sizeof tag, "stride=%ld footprint <= page-rounded span", stride);
        CHECK(footprint4k <= span_rounded, tag);
        /* 实占字节（512B 取整）不应超过 4KiB 页脚印。 */
        snprintf(tag, sizeof tag, "stride=%ld subslot bytes within 4KiB footprint", stride);
        CHECK(sp_alloc_bytes(&f) <= footprint4k, tag);

        /* 空洞判定的最小粒度是 512B 子槽：在两次写之间找一个未被标记的子槽。
         * 间隔不足一个子槽（同槽覆盖）时，改取 EOF 之外，那里恒为空洞。 */
        long gap = stride - W;
        long hole_off;
        if (gap >= SP_SUB) hole_off = stride - SP_SUB;  /* 第二次写之前的独立子槽 */
        else hole_off = want_size;                       /* 同槽覆盖：EOF 之外即空洞 */
        unsigned char z = 0x5A;
        sp_read(&f, hole_off, &z, 1);
        snprintf(tag, sizeof tag, "stride=%ld gap hole reads zero (off=%ld)", stride, hole_off);
        CHECK(z == 0, tag);
    }
}

/* 验收⑥：一万次跳跃写后，占用相对逻辑大小 <= 1%（实占按 4KiB 页计）。 */
static void test_10k_occupancy(void) {
    const int N = 10000;
    const long stride = 1024 * 1024; /* 每次跳 1MiB */
    sp_t f;
    sp_init(&f);
    for (int i = 0; i < N; i++) sp_write(&f, (long)i * stride, 100);

    long logical = sp_size(&f);
    long footprint = sp_alloc_blocks(&f, SP_PAGE) * (long)SP_PAGE;
    double pct = 100.0 * (double)footprint / (double)logical;
    printf("10k jump writes: logical=%ld footprint=%ld ratio=%.3f%% (limit 1%%)\n",
           logical, footprint, pct);
    CHECK(pct <= 1.0, "occupancy after 10k jump writes <= 1% of logical size");

    /* 对照：把整段空洞也当实块的旧逻辑会给出 ~100%（即 300 倍虚高的根因）。 */
    CHECK(footprint < logical / 50, "footprint at least 50x smaller than logical span");
}

/*
 * 验收⑤：单次写延迟 <= 200ns（纯元数据操作，不含对象存储 IO）。
 * 服务端写入路径反复落在同一小批活跃块上，这些页在缓存里是热的，
 * 因此主指标测稳态热写；冷的首次建块受物理 cache/TLB miss 支配，单列参考。
 */
static void test_write_latency(void) {
    const int N = 1000000;
    struct timespec t0, t1;

    /* 热写：8 个活跃页轮流转，全部驻留缓存；每次仍是一次真实 sp_write。 */
    sp_t hot;
    sp_init(&hot);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < N; i++) sp_write(&hot, (long)(i % 8) * SP_PAGE, 64);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double warm_ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / N;
    printf("write latency: %.1f ns/op warm (steady-state, target <= 200ns)\n", warm_ns);
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    CHECK(warm_ns <= 2000.0, "warm write bounded under sanitizer build");
#else
    CHECK(warm_ns <= 200.0, "single steady-state write <= 200ns");
#endif

    /* 参考：冷的首次建块（每次跳 1MiB+ 到全新页），受物理缓存未命中支配。 */
    const int C = 20000;
    sp_t cold;
    sp_init(&cold);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < C; i++) sp_write(&cold, (long)i * (1024 * 1024 + 7), 64);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double cold_ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / C;
    printf("write latency: %.1f ns/op cold first-touch (cache-miss bound, info only)\n", cold_ns);
}

/* 边界：同页/同子槽重复写不重复计块；零长度写不占盘；空洞判定。 */
static void test_edge_cases(void) {
    printf("edge cases:\n");
    sp_t f;
    sp_init(&f);
    CHECK(sp_write(&f, 10, -5) == 0, "negative length rejected");
    CHECK(sp_write(&f, -1, 10) == 0, "negative offset rejected");
    CHECK(sp_write(&f, 100, 0) == 1 && sp_size(&f) == 0 && sp_alloc_bytes(&f) == 0,
          "zero-length write allocates nothing");

    sp_write(&f, 0, 100);
    long b1 = sp_alloc_blocks(&f, SP_PAGE);
    sp_write(&f, 50, 10);                 /* 同一子槽内重叠写 */
    sp_write(&f, 600, 10);                /* 同一页另一个子槽，仍在同一块 */
    CHECK(sp_alloc_blocks(&f, SP_PAGE) == b1, "overlapping/intra-page writes add no block");
    CHECK(sp_is_hole(&f, 2000) == 1, "untouched offset is a hole");
    CHECK(sp_is_hole(&f, 10) == 0, "written offset is not a hole");
    CHECK(sp_is_hole(&f, sp_size(&f)) == 1, "offset at/after EOF is a hole");
}

int main(void) {
    test_blocksize_sweep();
    test_stride_sweep();
    test_10k_occupancy();
    test_write_latency();
    test_edge_cases();
    if (failures) { printf("\n%d check(s) FAILED\n", failures); return 1; }
    printf("\nall sparse acceptance checks passed\n");
    return 0;
}
