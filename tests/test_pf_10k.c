#include "pagefault.h"
#include "check.h"

/*
 * 条件 6/压测：一万页里没有一页被映射两次。
 * 每一页从不同地址反复缺页（模拟一天内几千次重复缺页），
 * 映射条数必须始终等于页数，而不是膨胀到几万条。
 */
#define N 10000
int main(void) {
    pft_t t;
    CHECK(pf_init_ex(&t, PF_4K, N) == PF_OK);

    for (int p = 0; p < N; p++)
        CHECK(pf_map(&t, (long)p * PF_4K) == PF_OK);
    CHECK(pf_mapped_count(&t) == N);

    /* 每页再用 3 个页内地址各缺页一次（共 3 万次重复），一次都不许新增映射 */
    long before = pf_mapped_count(&t);
    for (int rep = 0; rep < 3; rep++)
        for (int p = 0; p < N; p++)
            CHECK(pf_map(&t, (long)p * PF_4K + 1 + rep * 997) == PF_DUPLICATE);
    CHECK(pf_mapped_count(&t) == before);
    CHECK(pf_mapped_count(&t) == N);

    /* 每一页的任意地址仍然都读得到，框号在 [0,N) 内且互不重复 */
    int seen[N] = {0};
    for (int p = 0; p < N; p++) {
        long addr = (long)p * PF_4K + 123;
        CHECK(pf_present(&t, addr) == 1);
        int f = pf_frame(&t, addr);
        CHECK(f >= 0 && f < N);
        CHECK(seen[f] == 0);
        seen[f] = 1;
    }
    CHECK(pf_frames_free(&t) == 0);

    pf_destroy(&t);
    CHECK_SUMMARY("pagefault-10k-dedup");
}
