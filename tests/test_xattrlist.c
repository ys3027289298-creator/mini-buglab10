/*
 * test_xattrlist.c —— xattrlist 组件的默认自检（Makefile 以 ASan+UBSan 构建，
 * `make run` 会执行本程序）。
 *
 * 覆盖题面前四条功能性契约与规模/长度逐档要求：
 *   重名只列一次；不同名字各列一次；列出的名字都能按名查到；删掉的不列。
 * 60ns 性能闸门、万档逐档全 oracle 与随机 fuzz 在
 * tests/xattrlist_accept.c 中（`make xattr-accept`）执行。
 *
 * 任何断言失败都会累计并最终返回非零，供 `make run` / CI 判定。
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "xattrlist.h"

static int g_fail;

#define CHECK(cond, what) do { \
    if (!(cond)) { printf("FAIL: %s (%s:%d)\n", what, __FILE__, __LINE__); g_fail++; } \
} while (0)

static uint64_t rng_state = 0x2545F4914F6CDD1DULL;
static uint64_t rnd(void) {
    uint64_t x = rng_state;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    rng_state = x;
    return x;
}

/* 在列表 out[0..c) 中查找名字，返回出现次数（用于独立性校验）。 */
static int list_count_name(const char out[][XL_NAME_SIZE], int c, const char *name) {
    int hits = 0;
    for (int i = 0; i < c; i++)
        if (strcmp(out[i], name) == 0)
            hits++;
    return hits;
}

/* 校验“列表里每个名字都能按名查到且 get 往返一致”。 */
static int check_list_resolvable(const xlt_t *t, const char out[][XL_NAME_SIZE], int c) {
    for (int i = 0; i < c; i++) {
        char buf[XL_NAME_SIZE];
        if (!xl_find(t, out[i])) { printf("  listed name not found: %s\n", out[i]); return 0; }
        if (!xl_has(t, out[i])) { printf("  xl_has alias failed: %s\n", out[i]); return 0; }
        if (xl_lookup(t, out[i]) == NULL) { printf("  xl_lookup NULL: %s\n", out[i]); return 0; }
        if (!xl_get(t, out[i], buf, sizeof buf) || strcmp(buf, out[i]) != 0) {
            printf("  xl_get roundtrip failed: %s\n", out[i]); return 0;
        }
        /* cap=1 放不下任何非空名字（需要 len+1 >= 2 字节），必须拒绝。 */
        if (xl_get(t, out[i], buf, 1) != 0) {
            printf("  xl_get accepted undersized buffer for %s\n", out[i]); return 0;
        }
    }
    return 1;
}

/* [1] 原始缺陷场景：同名加两次，旧实现列两条；修复后只列一条。 */
static void sec_duplicate_repro(void) {
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    xl_init(&t);
    CHECK(xl_add(&t, "abc") == 1, "first add abc");
    CHECK(xl_add(&t, "abc") == 1, "second add abc (idempotent)");
    CHECK(xl_add(&t, "abc") == 1, "third add abc");
    int c = xl_list(&t, out, XL_CAP);
    printf("[1] duplicate repro: listed=%d count=%d (expect 1)\n", c, xl_count(&t));
    CHECK(c == 1, "duplicate name listed exactly once");
    CHECK(xl_count(&t) == 1, "count == 1");
    CHECK(strcmp(out[0], "abc") == 0, "listed name is abc");
    CHECK(list_count_name(out, c, "abc") == 1, "abc appears once in output");
    CHECK(xl_find(&t, "abc") == 1, "abc queryable by name");
}

/* [2] 非法参数与空指针安全。 */
static void sec_invalid_args(void) {
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    char too_long[XL_NAME_MAX + 2]; /* 66 字节：65 个字符 + NUL */
    memset(too_long, 'q', sizeof too_long - 1);
    too_long[sizeof too_long - 1] = '\0';

    xl_init(&t);
    CHECK(xl_add(NULL, "a") == 0, "add NULL table");
    CHECK(xl_add(&t, NULL) == 0, "add NULL name");
    CHECK(xl_add(&t, "") == 0, "add empty name");
    CHECK(xl_add(&t, too_long) == 0, "add 65-char name rejected");
    CHECK(xl_find(&t, NULL) == 0, "find NULL name");
    CHECK(xl_find(&t, "") == 0, "find empty name");
    CHECK(xl_del(&t, NULL) == 0, "del NULL name");
    CHECK(xl_list(NULL, out, XL_CAP) == 0, "list NULL table");
    CHECK(xl_list(&t, NULL, XL_CAP) == 0, "list NULL out");
    CHECK(xl_list(&t, out, 0) == 0, "list cap=0");
    CHECK(xl_list(&t, out, -1) == 0, "list negative cap");
    CHECK(xl_count(NULL) == 0, "count NULL table");
    CHECK(xl_add(&t, too_long) == 0 && xl_count(&t) == 0, "rejected long name not stored");
}

/* [3] 四条件混合场景：多个不同名字 + 重复加入 + 删除 + 别名。 */
static void sec_mixed_contract(void) {
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    xl_init(&t);

    const char *names[] = {"user.name", "user.uid", "group.name", "security.selinux",
                          "trusted.foo", "a", "Z", "xattr.list"};
    enum { NN = (int)(sizeof names / sizeof names[0]) };
    for (int i = 0; i < NN; i++) {
        CHECK(xl_add(&t, names[i]) == 1, "add distinct name");
        CHECK(xl_add(&t, names[i]) == 1, "re-add same name idempotent");
    }
    CHECK(xl_count(&t) == NN, "mixed count == distinct names");
    int c = xl_list(&t, out, XL_CAP);
    CHECK(c == NN, "mixed list length == distinct count");
    CHECK(check_list_resolvable(&t, out, c), "every listed name resolvable");
    for (int i = 0; i < NN; i++)
        CHECK(list_count_name(out, c, names[i]) == 1, "each distinct name once");

    /* 删除其中三个：主接口与两个别名都要生效。 */
    CHECK(xl_del(&t, "user.uid") == 1, "del user.uid");
    CHECK(xl_remove(&t, "a") == 1, "remove alias works");
    CHECK(xl_delete(&t, "Z") == 1, "delete alias works");
    CHECK(xl_del(&t, "user.uid") == 0, "double delete fails");
    CHECK(xl_find(&t, "user.uid") == 0, "deleted name not queryable");
    CHECK(xl_find(&t, "a") == 0 && xl_find(&t, "Z") == 0, "aliased deletes took effect");

    c = xl_list(&t, out, XL_CAP);
    CHECK(c == NN - 3, "list length after deletes");
    CHECK(check_list_resolvable(&t, out, c), "remaining listed names resolvable");
    for (int i = 0; i < NN; i++) {
        int deleted = !strcmp(names[i], "user.uid") || !strcmp(names[i], "a") || !strcmp(names[i], "Z");
        int hits = list_count_name(out, c, names[i]);
        if (deleted) CHECK(hits == 0, "deleted name absent from list");
        else CHECK(hits == 1, "surviving name present once");
    }

    /* 删除后重新加入：列表里仍只出现一次。 */
    CHECK(xl_add(&t, "user.uid") == 1, "re-add deleted name");
    CHECK(xl_add(&t, "user.uid") == 1, "re-add twice");
    c = xl_list(&t, out, XL_CAP);
    CHECK(c == NN - 2, "count after re-add");
    CHECK(list_count_name(out, c, "user.uid") == 1, "readded name listed once");
    CHECK(xl_find(&t, "user.uid") == 1, "readded name queryable");
}

/* [4] 名字长度 1..64 逐档：每档三个等长不同名字，重复/删除都正确。 */
static void sec_length_sweep(void) {
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    static char n1[XL_NAME_SIZE], n2[XL_NAME_SIZE], n3[XL_NAME_SIZE];

    for (int L = 1; L <= XL_NAME_MAX; L++) {
        xl_init(&t);
        for (int i = 0; i < L; i++) {
            n1[i] = (char)('a' + (i % 26));                 /* 循环小写 */
            n2[i] = (char)('A' + (i % 26));                 /* 循环大写，大小写不同 */
            n3[i] = (char)('0' + (i % 10));                 /* 数字串 */
        }
        n1[L] = n2[L] = n3[L] = '\0';
        /* 让 n1/n2/n3 在所有档位都互不相同（首字符字符集已不同：a/A/0；
         * 但 L 较长时循环会回到相同字符，首字符仍分别为 a/A/0，故仍不同）。 */

        CHECK(xl_add(&t, n1) == 1, "len sweep add n1");
        CHECK(xl_add(&t, n1) == 1, "len sweep dup n1");
        CHECK(xl_add(&t, n2) == 1, "len sweep add n2");
        CHECK(xl_add(&t, n3) == 1, "len sweep add n3");
        CHECK(xl_count(&t) == 3, "len sweep count 3");

        int c = xl_list(&t, out, XL_CAP);
        if (c != 3) { printf("FAIL: length L=%d list=%d\n", L, c); g_fail++; }
        CHECK(list_count_name(out, c, n1) == 1, "len L n1 once");
        CHECK(list_count_name(out, c, n2) == 1, "len L n2 once");
        CHECK(list_count_name(out, c, n3) == 1, "len L n3 once");
        CHECK(check_list_resolvable(&t, out, c), "len sweep all resolvable");
        char buf[XL_NAME_SIZE];
        CHECK(xl_get(&t, n1, buf, sizeof buf) == 1 && (int)strlen(buf) == L, "len L roundtrip length");

        CHECK(xl_del(&t, n2) == 1, "len sweep del n2");
        c = xl_list(&t, out, XL_CAP);
        CHECK(c == 2, "len sweep after delete count");
        CHECK(list_count_name(out, c, n2) == 0, "len sweep deleted absent");
        CHECK(xl_find(&t, n2) == 0, "len sweep deleted unfindable");
        CHECK(list_count_name(out, c, n1) == 1 && list_count_name(out, c, n3) == 1,
              "len sweep survivors intact");
    }
    printf("[4] name-length sweep 1..%d: all tiers passed\n", XL_NAME_MAX);
}

/* [5] 属性数规模档：检查点（含 10000）独立 oracle + 1..10000 单调逐档不变量。 */
static void sec_count_sweep(void) {
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    static char names[10000][XL_NAME_SIZE];
    static int mark[10001];

    /* 检查点：每个规模单独建表，用测试侧线性 oracle 核对集合。 */
    const int tiers[] = {1, 2, 3, 4, 5, 7, 8, 15, 16, 31, 32, 63, 64, 100, 255,
                         256, 999, 1000, 4096, 8192, 9999, 10000};
    for (unsigned ti = 0; ti < sizeof tiers / sizeof tiers[0]; ti++) {
        int n = tiers[ti];
        xl_init(&t);
        for (int i = 0; i < n; i++) {
            snprintf(names[i], sizeof names[i], "cp%05d", i + 1);
            if (xl_add(&t, names[i]) != 1) { printf("FAIL: checkpoint add n=%d i=%d\n", n, i); g_fail++; break; }
            if ((i & 7) == 0)
                CHECK(xl_add(&t, names[i]) == 1, "checkpoint duplicate idempotent");
        }
        int c = xl_list(&t, out, XL_CAP);
        CHECK(c == n && xl_count(&t) == n, "checkpoint list/count == n");
        CHECK(check_list_resolvable(&t, out, c), "checkpoint all resolvable");
        for (int i = 0; i < n; i++)
            CHECK(list_count_name(out, c, names[i]) == 1, "checkpoint each name once");
    }
    printf("[5a] count checkpoints up to 10000 passed\n");

    /* 完整 1..10000 逐档：单表单调追加，每一档都做独立排列校验
     * （名字固定格式 aDDDDD，手工解码，mark 代际戳去重）。 */
    xl_init(&t);
    for (int n = 1; n <= 10000; n++) {
        snprintf(names[n - 1], sizeof names[0], "a%05d", n);
        if (xl_add(&t, names[n - 1]) != 1) { printf("FAIL: sweep add n=%d\n", n); g_fail++; return; }
        if (xl_count(&t) != n) { printf("FAIL: count at n=%d\n", n); g_fail++; return; }
        int c = xl_list(&t, out, XL_CAP);
        if (c != n) { printf("FAIL: list length n=%d c=%d\n", n, c); g_fail++; return; }
        for (int k = 0; k < c; k++) {
            const char *p = out[k];
            int id = (p[1] - '0') * 10000 + (p[2] - '0') * 1000 + (p[3] - '0') * 100
                   + (p[4] - '0') * 10 + (p[5] - '0');
            if (p[0] != 'a' || p[6] != '\0' || id < 1 || id > n || mark[id] == n) {
                printf("FAIL: permutation at n=%d row=%s id=%d\n", n, p, id); g_fail++; return;
            }
            mark[id] = n;
            if (!xl_find(&t, out[k])) { printf("FAIL: unfindable at n=%d %s\n", n, out[k]); g_fail++; return; }
        }
        for (int id = 1; id <= n; id++)
            if (mark[id] != n) { printf("FAIL: missing id=%d at tier n=%d\n", id, n); g_fail++; return; }
    }
    printf("[5b] exhaustive count sweep 1..10000 (per-tier permutation oracle) passed\n");

    /* 上层遍历模拟：列表被遍历处理时，10000 个名字各处理一次。 */
    static int processed[10001];
    int c = xl_list(&t, out, XL_CAP);
    int total_processed = 0;
    for (int k = 0; k < c; k++) {
        int id = (out[k][1] - '0') * 10000 + (out[k][2] - '0') * 1000 + (out[k][3] - '0') * 100
               + (out[k][4] - '0') * 10 + (out[k][5] - '0');
        if (processed[id]) { printf("FAIL: upper layer processed %s twice\n", out[k]); g_fail++; }
        processed[id] = 1;
        total_processed++;
    }
    CHECK(total_processed == 10000, "upper-layer traversal processes exactly 10000");
}

/* [6] 随机增删查与暴力参考模型对拍。 */
static void sec_fuzz_oracle(void) {
    enum { O = 256, STEPS = 6000 };
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    static char oracle[O][XL_NAME_SIZE];
    static int alive[O];
    int no = 0;
    rng_state = 0x123456789abcdef0ULL;
    xl_init(&t);

    for (int step = 0; step < STEPS; step++) {
        int op = (int)(rnd() % 3);
        int id = (int)(rnd() % O);
        char nm[XL_NAME_SIZE];
        snprintf(nm, sizeof nm, "f%04d", id);
        if (op == 0) {
            CHECK(xl_add(&t, nm) == 1, "fuzz add");
            if (!alive[id]) {
                alive[id] = 1;
                memcpy(oracle[no++], nm, strlen(nm) + 1);
            }
        } else if (op == 1) {
            xl_del(&t, nm);
            if (alive[id]) {
                alive[id] = 0;
                for (int j = 0; j < no; j++) {
                    if (strcmp(oracle[j], nm) == 0) {
                        no--;
                        if (j != no) memcpy(oracle[j], oracle[no], XL_NAME_SIZE);
                        break;
                    }
                }
            }
        } else {
            CHECK(xl_find(&t, nm) == alive[id], "fuzz query matches oracle");
        }
    }
    int c = xl_list(&t, out, XL_CAP);
    CHECK(c == no && xl_count(&t) == no, "fuzz final count matches oracle");
    for (int i = 0; i < no; i++)
        CHECK(xl_find(&t, oracle[i]) == 1, "fuzz oracle name present");
    for (int k = 0; k < c; k++) {
        int found = 0;
        for (int i = 0; i < no; i++)
            if (strcmp(out[k], oracle[i]) == 0) { found = 1; break; }
        CHECK(found, "fuzz listed name belongs to oracle set");
    }
    printf("[6] fuzz oracle: %d steps, final unique=%d, all matched\n", STEPS, no);
}

int main(void) {
    printf("=== test_xattrlist (default ASan/UBSan build) ===\n");
    printf("sizeof(xlent_t)=%zu sizeof(xlt_t)=%zu XL_CAP=%d XL_NAME_MAX=%d\n",
           sizeof(xlent_t), sizeof(xlt_t), XL_CAP, XL_NAME_MAX);
    sec_duplicate_repro();
    sec_invalid_args();
    sec_mixed_contract();
    sec_length_sweep();
    sec_count_sweep();
    sec_fuzz_oracle();
    if (g_fail == 0) {
        printf("XATTRLIST TEST: PASS —— 前四条契约 + 长度/规模逐档全部通过\n");
        return 0;
    }
    printf("XATTRLIST TEST: FAIL (%d check failures)\n", g_fail);
    return 1;
}
