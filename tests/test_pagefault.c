#include "pagefault.h"
#include "check.h"

/* 条件 1/3：同一页里的多个地址只映射一次，且映射后页内任意地址都读得到。 */
int main(void) {
    pft_t t;
    pf_init(&t);

    CHECK(pf_map(&t, 4096) == PF_OK);                 /* 页 1 的页首 */
    CHECK(pf_map(&t, 5000) == PF_DUPLICATE);          /* 同一页，第二次 */
    CHECK(pf_map(&t, 8191) == PF_DUPLICATE);          /* 同一页的页尾 */
    CHECK(pf_mapped_count(&t) == 1);                  /* 只占一页/一个框 */

    CHECK(pf_present(&t, 4096) == 1);
    CHECK(pf_present(&t, 5000) == 1);
    CHECK(pf_present(&t, 8191) == 1);
    CHECK(pf_present(&t, 0) == 0);                    /* 别的页读不到 */
    CHECK(pf_frame(&t, 5000) == 0);                   /* 同一页拿到同一个框号 */

    pf_destroy(&t);
    CHECK_SUMMARY("pagefault-samepage");
}
