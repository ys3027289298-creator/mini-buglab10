#include "pagefault.h"
#include "check.h"

/*
 * 条件 8：地址从页首到页尾，每一档页大小下前三条都成立。
 * 只在页首映射一次，页内一批采样地址（含首尾、中点、边界外第一个字节）都要正确。
 */
static const long gears[] = { PF_4K, PF_8K, PF_64K, PF_1M, PF_4M, PF_16M, PF_64M };

int main(void) {
    for (unsigned g = 0; g < sizeof(gears) / sizeof(gears[0]); g++) {
        long ps = gears[g];
        pft_t t;
        CHECK(pf_init_ex(&t, ps, 4) == PF_OK);

        long base = 7 * ps;
        CHECK(pf_map(&t, base) == PF_OK);               /* 页首建立映射 */

        long offsets[] = { 0, 1, ps / 2, ps - 2, ps - 1 };
        for (unsigned k = 0; k < sizeof(offsets) / sizeof(offsets[0]); k++) {
            long a = base + offsets[k];
            CHECK(pf_present(&t, a) == 1);              /* 页内任意地址读得到 */
            CHECK(pf_map(&t, a) == PF_DUPLICATE);       /* 再缺页也不重复映射 */
        }
        CHECK(pf_mapped_count(&t) == 1);

        /* 边界：紧邻的下一页第一个字节不属于本页 */
        CHECK(pf_present(&t, base + ps) == 0);
        CHECK(pf_present(&t, base - 1) == 0);
        CHECK(pf_map(&t, base + ps) == PF_OK);
        CHECK(pf_mapped_count(&t) == 2);

        pf_destroy(&t);
    }
    CHECK_SUMMARY("pagefault-addrs");
}
