/* inodetable 组件单元测试：回归“按节点号取大小不判容量、越界读到
 * 相邻节点长度”的缺陷。由 Makefile 默认以 ASan+UBSan 构建并随
 * `make run` 执行；完整八项指标见 tests/inodetable_accept.c。 */
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include "inodetable.h"

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
        failures++; \
    } \
} while (0)

int main(void) {
    /* 报告中的原始场景：默认容量 32 的表，分配 0 号并写入自己的长度。 */
    itt_t t;
    CHECK(it_init(&t) == 1, "it_init default cap");
    CHECK(it_cap(&t) == IT, "default capacity is IT=32");
    CHECK(it_count(&t) == 0, "empty count");

    int a = it_alloc(&t);
    CHECK(a == 0, "first alloc returns node 0");
    CHECK(it_count(&t) == 1, "count after alloc");
    CHECK(it_set_size(&t, a, 1234567L) == 1, "set own size");

    long sz = -1;
    CHECK(it_size(&t, a, &sz) == 1, "in-range lookup succeeds");
    CHECK(sz == 1234567L, "in-range returns this node's own size");

    /* 缺陷现场：号 40 超过容量 32。修复后必须返回失败，
     * 且 ASan/UBSan 不得在取大小那一行报越界读。 */
    long sentinel = -777L;
    sz = sentinel;
    CHECK(it_size(&t, 40, &sz) == 0, "no=40 beyond cap must fail");
    CHECK(sz == sentinel, "failed lookup must not write *size");

    /* 边界号与非法号：31 是最后一个合法槽（未分配 -> 失败但不越界），
     * 32 起全部越界；负数同样拒绝。 */
    CHECK(it_size(&t, 31, &sz) == 0, "no=31 unused in-range -> fail");
    for (int no = 32; no <= 64; no++) {
        sz = sentinel;
        CHECK(it_size(&t, no, &sz) == 0, "no>=cap must fail");
        CHECK(sz == sentinel, "oob must leave *size untouched");
    }
    CHECK(it_size(&t, -1, &sz) == 0, "negative no must fail");
    CHECK(it_size(&t, INT_MIN, &sz) == 0, "INT_MIN no must fail");

    /* 容量以内取到自己的：给 0..31 全部写入互不相同的长度，逐个核对。 */
    for (int no = 0; no < IT; no++)
        CHECK(it_set(&t, no, no & 3, 1000L + no * 37L) == 1, "populate slot");
    CHECK(it_count(&t) == (size_t)IT, "all 32 slots used");
    for (int no = 0; no < IT; no++) {
        long got = 0;
        CHECK(it_size(&t, no, &got) == 1, "every in-range no hits");
        CHECK(got == 1000L + (long)no * 37L, "every no gets own length");
        long got2 = 0;
        CHECK(it_size(&t, no, &got2) == 1 && got2 == got, "repeat is identical");
    }

    /* 只读性：整表快照后做一轮全量读取，字节级内容不得变化。 */
    itent_t snap[IT];
    memcpy(snap, t.e, sizeof(snap));
    long acc = 0;
    for (int no = 0; no < IT; no++) {
        long got;
        if (it_size(&t, no, &got) == 1) acc += got;
    }
    CHECK(memcmp(snap, t.e, sizeof(snap)) == 0, "lookup does not modify table");
    CHECK(acc == (long)(IT * 1000) + 37L * (IT * (IT - 1) / 2), "read sum stable");

    /* 空指针防护。 */
    CHECK(it_size(NULL, 0, &sz) == 0, "NULL table fails");
    CHECK(it_size(&t, 0, NULL) == 0, "NULL out pointer fails");

    it_fini(&t);
    it_fini(&t); /* 可重复释放 */

    /* 可配置容量 + 堆生命周期包装。 */
    itt_t *p = it_create(1024);
    CHECK(p != NULL, "it_create(1024)");
    CHECK(it_cap(p) == 1024, "exact capacity honored");
    CHECK(it_set_size(p, 1023, 4242L) == 1, "last slot writable");
    CHECK(it_set_size(p, 1024, 1L) == 0, "cap index rejected");
    long v = 0;
    CHECK(it_size(p, 1023, &v) == 1 && v == 4242L, "last slot readable");
    it_destroy(p);

    if (failures == 0) {
        printf("inodetable unit: ALL PASS\n");
        return 0;
    }
    printf("inodetable unit: %d CHECK(S) FAILED\n", failures);
    return 1;
}
