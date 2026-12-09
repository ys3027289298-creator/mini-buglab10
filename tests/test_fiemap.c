#include <stdio.h>
#include "fiemap.h"
#include "check.h"

/*
 * 原始演示用例（buglab10 fiemap）：
 *   区间 A=[0,100)   -> 物理块 10
 *   区间 B=[100,200) -> 物理块 20
 * 接缝偏移 100 是 B 的第一个字节，必须归 B（旧闭区间实现错误返回 10）。
 */
int main(void) {
    fmt_t t;
    fm_init(&t);
    CHECK(fm_add(&t, 0, 100, 10) == 1);
    CHECK(fm_add(&t, 100, 100, 20) == 1);
    CHECK(fm_build(&t) == 1);

    printf("fiemap: off=100 -> %ld (expect 20, 接缝归后段)\n", fm_lookup64(&t, 100));
    CHECK(fm_lookup(&t, 100) == 20);   /* 本次缺陷的直接回归点 */
    CHECK(fm_lookup(&t, 0) == 10);
    CHECK(fm_lookup(&t, 99) == 10);
    CHECK(fm_lookup(&t, 50) == 10);    /* 区间中间归自己 */
    CHECK(fm_lookup(&t, 199) == 20);
    CHECK(fm_lookup(&t, 200) == -1);   /* 表尾之外找不到 */
    CHECK(fm_lookup(&t, -1) == -1);    /* 负偏移找不到 */

    /* 同一偏移查两次结果相同 */
    for (int i = 0; i < 32; i++) CHECK(fm_lookup(&t, 100) == 20);

    /* 不调用 fm_build 的回退路径也必须正确（旧调用方式兼容） */
    fmt_t u;
    fm_init(&u);
    fm_add(&u, 0, 100, 10);
    fm_add(&u, 100, 100, 20);
    CHECK(fm_lookup(&u, 100) == 20);
    CHECK(fm_lookup(&u, 50) == 10);
    CHECK(fm_lookup(&u, 200) == -1);
    fm_destroy(&u);

    fment_t ent;
    CHECK(fm_find(&t, 100, &ent) == 1);
    CHECK(ent.start == 100 && ent.len == 100 && ent.phys == 20);
    CHECK(fm_find(&t, 200, &ent) == 0);

    fm_destroy(&t);
    CHECK_SUMMARY("fiemap");
}
