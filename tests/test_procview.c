#include "procview.h"
#include "check.h"

/* 前端接口：按进程展示映射页数，同页去重后计数才准。 */
int main(void) {
    pft_t a, b;
    pf_init_ex(&a, PF_4K, 100);
    pf_init_ex(&b, PF_64M, 100);

    procview_t pv;
    pv_init(&pv);
    CHECK(pv_register(&pv, 1001, &a) == 0);
    CHECK(pv_register(&pv, 1002, &b) == 0);
    CHECK(pv_register(&pv, 1001, &a) == -1);        /* 重复 pid 拒绝 */
    CHECK(pv_proc_count(&pv) == 2);

    pf_map(&a, 10 * PF_4K);
    pf_map(&a, 10 * PF_4K + 99);                     /* 同页，不计第二页 */
    pf_map(&a, 11 * PF_4K);
    for (int p = 0; p < 5; p++) pf_map(&b, (long)p * PF_64M);

    CHECK(pv_mapped_pages(&pv, 1001) == 2);
    CHECK(pv_mapped_pages(&pv, 1002) == 5);
    CHECK(pv_frames_used(&pv, 1001) == 2);
    CHECK(pv_mapped_pages(&pv, 9999) == -1);         /* 未知进程 */
    CHECK(pv_find(&pv, 1002) == &b);

    pf_destroy(&a);
    pf_destroy(&b);
    CHECK_SUMMARY("procview");
}
