#include "fiemap.h"
#include "check.h"

/*
 * 验收条件 8：区间长度从 1 字节改到 1MiB，每一档都满足前三条
 * （接缝归后段 / 中间归自己 / 区间外找不到）。
 * 档位取 2 的幂及其相邻奇数（1,2,3,4,7,8,...,262144,1048576），
 * 每档构造 6 个等长相邻区间；另构造“同长度但中间留空洞”的表，
 * 确认空洞处与真接缝区分开。
 */

static const long LENS[] = {
    1, 2, 3, 4, 7, 8, 15, 16, 31, 32, 63, 64, 127, 128,
    255, 256, 512, 1024, 4096, 65536, 262144, 1048576
};
#define NSEG 6

int main(void) {
    int ntier = (int)(sizeof(LENS) / sizeof(LENS[0]));
    for (int ti = 0; ti < ntier; ti++) {
        long L = LENS[ti];
        fmt_t t;
        fm_init(&t);
        for (int i = 0; i < NSEG; i++)
            CHECK(fm_add(&t, (long)i * L, L, 1000 + i) == 1);
        CHECK(fm_build(&t) == 1);

        /* 条件 2：每段首/中/尾字节归自己。L=1 时首即尾、中点=首。 */
        for (int i = 0; i < NSEG; i++) {
            long base = (long)i * L;
            CHECK(fm_lookup64(&t, base) == 1000 + i);                 /* 首字节 */
            CHECK(fm_lookup64(&t, base + L / 2) == 1000 + i);          /* 中间 */
            CHECK(fm_lookup64(&t, base + L - 1) == 1000 + i);          /* 尾字节 */
        }

        /* 条件 1：相邻接缝 k*L（k=1..NSEG-1）归后段 k。 */
        for (int k = 1; k < NSEG; k++)
            CHECK(fm_lookup64(&t, (long)k * L) == 1000 + k);

        /* 条件 3：表外找不到。 */
        CHECK(fm_lookup64(&t, -1) == -1);
        CHECK(fm_lookup64(&t, (long)NSEG * L) == -1);                 /* 整表末尾 */
        CHECK(fm_lookup64(&t, (long)NSEG * L + L / 2) == -1);

        fm_destroy(&t);

        /* 同长度、但两段之间留一个 L 字节空洞：
         *   段0=[0,L) 块1；段1=[2L,3L) 块2。
         * off=L 是段0右端点也是空洞起点 -> 找不到（不能误归段1）；
         * off=2L 才是段1的接缝起点 -> 归段1。 */
        fmt_t g;
        fm_init(&g);
        CHECK(fm_add(&g, 0, L, 1) == 1);
        CHECK(fm_add(&g, 2 * L, L, 2) == 1);
        CHECK(fm_build(&g) == 1);
        CHECK(fm_lookup64(&g, L - 1) == 1);
        CHECK(fm_lookup64(&g, L) == -1);          /* 空洞首字节（=段0右端点），不是接缝 */
        /* 空洞中点：gap=[L,2L)；L=1 时空洞只有 L 这一个字节，L+L/2==L */
        CHECK(fm_lookup64(&g, L + L / 2) == -1);
        CHECK(fm_lookup64(&g, 2 * L) == 2);       /* 真接缝归后段 */
        CHECK(fm_lookup64(&g, 2 * L + L - 1) == 2);
        CHECK(fm_lookup64(&g, 3 * L) == -1);
        fm_destroy(&g);

        printf("  length tier L=%8ld bytes: seam/middle/outside/gap ok\n", L);
    }

    if (check_fails == 0)
        printf("LENGTH-TIERS: PASS —— %d 个长度档（1B..1MiB）前三条全部成立\n", ntier);
    CHECK_SUMMARY("fiemap-length-tiers");
}
