#include "pagefault.h"
#include "check.h"

/*
 * 释放/重映射压力：反复释放再映射，验证开址寻址表的回填删除正确，
 * 不会留下探测洞导致“明明映射过却查不到”，框数始终不越上限。
 */
#define FRAMES 64
#define ROUNDS 200
int main(void) {
    pft_t t;
    CHECK(pf_init_ex(&t, PF_4K, FRAMES) == PF_OK);

    for (int r = 0; r < ROUNDS; r++) {
        /* 把框占满 */
        for (int p = 0; p < FRAMES; p++) CHECK(pf_map(&t, (long)p * PF_4K) == PF_OK);
        CHECK(pf_mapped_count(&t) == FRAMES);
        CHECK(pf_map(&t, 999L * PF_4K) == PF_FULL);

        /* 释放偶数页，并确认它们读不到、奇数页仍读得到 */
        for (int p = 0; p < FRAMES; p += 2) CHECK(pf_release(&t, (long)p * PF_4K) == 1);
        for (int p = 0; p < FRAMES; p++) {
            int expect = (p % 2 == 1);
            CHECK(pf_present(&t, (long)p * PF_4K + 3) == expect);
        }
        CHECK(pf_mapped_count(&t) == FRAMES / 2);

        /* 重新映射回偶数页（含重复调用），最终又占满 */
        for (int p = 0; p < FRAMES; p += 2) {
            CHECK(pf_map(&t, (long)p * PF_4K) == PF_OK);
            CHECK(pf_map(&t, (long)p * PF_4K + 7) == PF_DUPLICATE);
        }
        CHECK(pf_mapped_count(&t) == FRAMES);
        for (int p = 0; p < FRAMES; p++) CHECK(pf_present(&t, (long)p * PF_4K) == 1);

        /* 清空重来，下一轮在同一张表上继续，检验回填后表结构仍健康 */
        for (int p = 0; p < FRAMES; p++) pf_release(&t, (long)p * PF_4K);
        CHECK(pf_mapped_count(&t) == 0);
    }

    /* 负地址：按向负无穷取整归页，不能和地址 0 撞到同一页 */
    CHECK(pf_map(&t, -8000) == PF_OK);                  /* 页 -2 */
    CHECK(pf_present(&t, -4097) == 1);                  /* -4097 同在页 -2 */
    CHECK(pf_map(&t, -4097) == PF_DUPLICATE);
    CHECK(pf_present(&t, 0) == 0);                      /* 地址 0 在页 0，没被映射 */
    CHECK(pf_present(&t, -4096) == 0);                  /* 页 -1 是另一页 */
    CHECK(pf_present(&t, -8192) == 1);                  /* 页 -2 的页首 */
    CHECK(pf_map(&t, -1) == PF_OK);                     /* 页 -1，独立一页 */
    CHECK(pf_present(&t, -4096) == 1);
    CHECK(pf_mapped_count(&t) == 2);

    pf_destroy(&t);
    CHECK_SUMMARY("pagefault-churn");
}
