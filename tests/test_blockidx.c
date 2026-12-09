/* blockidx 组件单元测试：回归“删除索引后仍查到旧物理块”的缺陷。
 * 由 Makefile 默认以 ASan+UBSan 构建并随 `make run` 执行。 */
#include <stdio.h>
#include <stdlib.h>
#include "blockidx.h"

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
        failures++; \
    } \
} while (0)

int main(void) {
    bitab_t t;
    CHECK(bi_init_cap(&t, BI_DEFAULT_CAP) == 1, "init cap 32");
    CHECK(bi_slots(&t) == 32, "default slot count is 32");
    CHECK(bi_count(&t) == 0, "empty count");

    /* 报告中的原始场景：logic=5 -> phys=100，删除后必须查不到。 */
    CHECK(bi_set(&t, 5, 100) == 1, "set 5->100");
    CHECK(bi_get(&t, 5) == 100, "before delete get5=100");
    CHECK(bi_del(&t, 5) == 1, "del 5");
    CHECK(bi_get(&t, 5) == -1, "after delete get5 must be -1");
    CHECK(bi_count(&t) == 0, "count back to 0 after delete");
    CHECK(bi_del(&t, 5) == 0, "delete absent returns 0");

    /* 删除后再写入同一逻辑块：必须返回新物理块，不得沿用旧值。 */
    CHECK(bi_set(&t, 5, 0x51A7) == 1, "rewrite 5 -> new phys");
    CHECK(bi_get(&t, 5) == 0x51A7, "rewrite returns new phys");
    CHECK(bi_get(&t, 5) != 100, "never returns stale phys 100");
    CHECK(bi_count(&t) == 1, "count stays 1 on rewrite");

    /* 更新已存在键只改值、不增条数。 */
    CHECK(bi_set(&t, 5, 0xDEAD) == 1, "update 5");
    CHECK(bi_get(&t, 5) == 0xDEAD, "updated value");
    CHECK(bi_count(&t) == 1, "count still 1 after update");

    /* 32 档小容量下的删除/插入往返与计数。 */
    for (long i = 0; i < 64; i++) {
        CHECK(bi_set(&t, 1000 + i, 2000 + i) == 1, "fill grow");
    }
    CHECK(bi_count(&t) == 65, "count 1 + 64 after auto grow");
    for (long i = 0; i < 64; i++)
        CHECK(bi_get(&t, 1000 + i) == 2000 + i, "grown table lookup");
    for (long i = 0; i < 64; i += 2)
        CHECK(bi_del(&t, 1000 + i) == 1, "delete even");
    CHECK(bi_count(&t) == 33, "count after half delete");
    for (long i = 0; i < 64; i++) {
        long got = bi_get(&t, 1000 + i);
        if (i % 2 == 0) CHECK(got == -1, "deleted key absent after shift");
        else            CHECK(got == 2000 + i, "survivor intact after shift");
    }

    bi_fini(&t);

    /* 堆包装生命周期。 */
    bitab_t *p = bi_create(128);
    CHECK(p != NULL, "bi_create");
    CHECK(bi_set(p, 7, 77) == 1, "create set");
    CHECK(bi_get(p, 7) == 77, "create get");
    bi_destroy(p);

    if (failures == 0) {
        printf("blockidx unit: ALL PASS\n");
        return 0;
    }
    printf("blockidx unit: %d CHECK(S) FAILED\n", failures);
    return 1;
}
