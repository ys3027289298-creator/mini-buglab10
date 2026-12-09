#include "pagefault.h"
#include "check.h"

/*
 * 条件 7：页大小从 4M 改到 64M 每一档（含更小的档），前四条都成立。
 * 逐档验证：同页去重、异页各映射一次、框数上限。
 */
static const long gears[] = { PF_4K, PF_8K, PF_64K, PF_1M, PF_4M, PF_16M, PF_64M };

int main(void) {
    for (unsigned g = 0; g < sizeof(gears) / sizeof(gears[0]); g++) {
        long ps = gears[g];
        pft_t t;
        CHECK(pf_init_ex(&t, ps, 8) == PF_OK);

        /* 同页两个地址 -> 一条映射 */
        CHECK(pf_map(&t, 3 * ps) == PF_OK);
        CHECK(pf_map(&t, 3 * ps + ps / 2) == PF_DUPLICATE);
        CHECK(pf_map(&t, 3 * ps + ps - 1) == PF_DUPLICATE);
        CHECK(pf_mapped_count(&t) == 1);

        /* 不同页各自映射，直到 8 个框用完 */
        for (int p = 0; p < 7; p++)
            CHECK(pf_map(&t, (long)(100 + p) * ps) == PF_OK);
        CHECK(pf_mapped_count(&t) == 8);
        CHECK(pf_frames_free(&t) == 0);
        CHECK(pf_map(&t, 999L * ps) == PF_FULL);
        CHECK(pf_mapped_count(&t) == 8);

        pf_destroy(&t);
    }

    /* 非法页大小（非 2 的幂、越界）必须拒绝 */
    pft_t bad;
    CHECK(pf_init_ex(&bad, 4097, 8) == PF_BADARG);
    CHECK(pf_init_ex(&bad, 2 * PF_64M, 8) == PF_BADARG);
    CHECK(pf_init_ex(&bad, 2048, 8) == PF_BADARG);
    CHECK_SUMMARY("pagefault-gears");
}
