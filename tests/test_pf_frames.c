#include "pagefault.h"
#include "check.h"

/* 条件 2/4：不同页各映射一次；映射页数不超过物理框数，框用完返回 PF_FULL。 */
int main(void) {
    pft_t t;
    CHECK(pf_init_ex(&t, PF_4K, 4) == PF_OK);        /* 只有 4 个物理框 */

    for (int p = 0; p < 4; p++) {
        long addr = (long)(p + 10) * PF_4K;           /* 4 个不同页 */
        CHECK(pf_map(&t, addr) == PF_OK);
        CHECK(pf_mapped_count(&t) == p + 1);
    }
    CHECK(pf_frames_free(&t) == 0);
    CHECK(pf_map(&t, 14L * PF_4K) == PF_FULL);       /* 第 5 页：框用光 */
    CHECK(pf_mapped_count(&t) == 4);                 /* 映射页数被框数卡住 */

    /* 框满时同页重复访问仍然去重，不会因去重逻辑多占或误报 FULL */
    CHECK(pf_map(&t, 10L * PF_4K + 100) == PF_DUPLICATE);
    CHECK(pf_mapped_count(&t) == 4);

    /* 回收一个框后又能映射新页 */
    CHECK(pf_release(&t, 10L * PF_4K) == 1);
    CHECK(pf_frames_free(&t) == 1);
    CHECK(pf_present(&t, 10L * PF_4K + 5) == 0);
    CHECK(pf_map(&t, 14L * PF_4K) == PF_OK);
    CHECK(pf_mapped_count(&t) == 4);

    pf_destroy(&t);
    CHECK_SUMMARY("pagefault-frames");
}
