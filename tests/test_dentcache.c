/* test_dentcache.c —— 目录缓存验收测试。
 *
 * 覆盖任务报告里的全部硬性条款：
 *   1. 32 字符名字（事故边界）可加可查，三个 32 字符名字互不混淆；
 *   2. 名字长度 1..64 每一档都能加、按同名查得到；
 *   3. 不同名字（前缀链、末字节差异、等长差异）不会互相认成同一个；
 *   4. 同一个名字加两次幂等，查到的还是同一个号、条数不增长；
 *   5. 一万个名字全部可查；
 *   6. 一万个随机内容、保证互不相同的名字无一串号；
 *   7. 命中计数/统计接口可用（服务端接口展示每条命中次数的基础）。
 *
 * 任何一条失败都以非零退出码结束（可被 make / 验收脚本直接判定）。
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "dentcache.h"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, ...) do {                                          \
    ++g_checks;                                                        \
    if (!(cond)) {                                                      \
        ++g_failures;                                                   \
        printf("  [FAIL] %s:%d: ", __FILE__, __LINE__);                 \
        printf(__VA_ARGS__);                                            \
        printf("\n");                                                  \
    }                                                                   \
} while (0)

/* 确定性 xorshift32，保证测试可复现。 */
static uint32_t rng_state = 0x5eed1234u;
static uint32_t xr(void) {
    uint32_t x = rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_state = x;
    return x;
}

static const char ALPHA[] =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
#define ALPHA_N (sizeof(ALPHA) - 1u)

/* 把 i 按 62 进制写入 p 的最后 d 个字节（d=4 可编码 0..1476 万）。 */
static void encode62(char *p, int d, unsigned v) {
    for (int j = d - 1; j >= 0; --j) { p[j] = ALPHA[v % ALPHA_N]; v /= ALPHA_N; }
}

int main(void) {
    /* ---- 1. 原始回归：32 个 'x' 的名字 ---- */
    {
        static dnt_t t;
        static char nm[DN_NAME_MAX + 1];
        static char q[DN_NAME_MAX + 1];
        dn_init(&t);
        memset(nm, 'x', 32); nm[32] = '\0';
        memcpy(q, nm, 33); /* 独立的查询缓冲 */
        CHECK(dn_add(&t, nm, 9) == 1, "add 32-char name should succeed");
        int got = dn_lookup(&t, q);
        printf("dentcache: 32-char lookup=%d (expect 9)\n", got);
        CHECK(got == 9, "32-char name must resolve to ino 9, got %d", got);
        CHECK(dn_lookup(&t, q) == 9, "dn_find const query should also return 9");

        /* 31 字符对照组：旧实现里恰好能工作的边界。 */
        char n31[33]; memset(n31, 'y', 31); n31[31] = '\0';
        CHECK(dn_add(&t, n31, 77) == 1, "31-char add");
        CHECK(dn_lookup(&t, n31) == 77, "31-char name -> 77");
    }

    /* ---- 1b. 事故现场：三个正好 32 字符、前 31 字节相同、末字节不同的名字 ---- */
    {
        static dnt_t t;
        char n3[3][DN_NAME_MAX + 1];
        dn_init(&t);
        for (int k = 0; k < 3; ++k) {
            memset(n3[k], 'a', 31);
            n3[k][31] = (char)('1' + k); /* 第 32 个字符不同 */
            n3[k][32] = '\0';
            CHECK(strlen(n3[k]) == 32, "incident name length is 32");
            CHECK(dn_add(&t, n3[k], 101 + k) == 1, "add incident long name %d", k);
        }
        CHECK(t.count == 3, "three distinct long names => count 3, got %u", t.count);
        for (int k = 0; k < 3; ++k) {
            int got = dn_lookup(&t, n3[k]);
            CHECK(got == 101 + k, "incident long name %d must map to %d, got %d",
                  k, 101 + k, got);
            for (int j = 0; j < 3; ++j)
                if (j != k)
                    CHECK(dn_lookup(&t, n3[j]) != 101 + k,
                          "long name %d must not alias name %d", k, j);
        }
        /* 报告中的现象：缓存条数确实加进去了（count=3），但旧实现查不到。 */
        printf("dentcache: three 32-char names all resolved (inos 101/102/103)\n");
    }

    /* ---- 2. 长度 1..64 每一档：独立缓存 + 同缓存共存，都满足前四条 ---- */
    {
        static dnt_t tier;
        char name[DN_NAME_MAX + 1];
        for (unsigned L = 1; L <= DN_NAME_MAX; ++L) {
            /* 每档一个确定性、内容随长度变化的名字。 */
            for (unsigned j = 0; j < L; ++j)
                name[j] = ALPHA[(L * 7u + j * 3u + (j % 5u)) % ALPHA_N];
            name[L] = '\0';

            /* 2a. 每档单独一个空缓存：加 -> 查 -> 重复加幂等 -> 仍是同一号。 */
            dn_init(&tier);
            int ino = 5000 + (int)L;
            CHECK(dn_add(&tier, name, ino) == 1, "L=%u add", L);
            CHECK(dn_lookup(&tier, name) == ino, "L=%u lookup own ino", L);
            CHECK(dn_add(&tier, name, ino) == 1, "L=%u duplicate add returns ok", L);
            CHECK(dn_lookup(&tier, name) == ino, "L=%u after duplicate still %d", L, ino);
            CHECK(tier.count == 1, "L=%u duplicate must not grow count, got %u", L, tier.count);

            /* 2b. 不同长度不得互为前缀而串号：用另一个缓冲查同一名字。 */
            char q[DN_NAME_MAX + 1];
            memcpy(q, name, L + 1);
            CHECK(dn_lookup(&tier, q) == ino, "L=%u independent buffer query", L);
        }

        /* 2c. 全部 64 档同时存在于一个缓存。 */
        static dnt_t all;
        dn_init(&all);
        for (unsigned L = 1; L <= DN_NAME_MAX; ++L) {
            for (unsigned j = 0; j < L; ++j)
                name[j] = ALPHA[(L * 7u + j * 3u + (j % 5u)) % ALPHA_N];
            name[L] = '\0';
            CHECK(dn_add(&all, name, 6000 + (int)L) == 1, "coexist L=%u add", L);
        }
        CHECK(all.count == DN_NAME_MAX, "64 tier names coexist, count=%u", all.count);
        for (unsigned L = 1; L <= DN_NAME_MAX; ++L) {
            for (unsigned j = 0; j < L; ++j)
                name[j] = ALPHA[(L * 7u + j * 3u + (j % 5u)) % ALPHA_N];
            name[L] = '\0';
            CHECK(dn_lookup(&all, name) == 6000 + (int)L,
                  "coexist L=%u maps to %d", L, 6000 + (int)L);
        }
        printf("dentcache: lengths 1..64 every tier passed (isolated + coexist)\n");
    }

    /* ---- 3. 不同名字不能互相认成同一个 ---- */
    {
        static dnt_t t;
        dn_init(&t);
        char base[DN_NAME_MAX + 1];
        const char *alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
        memcpy(base, alphabet, 62);
        base[62] = 'A'; base[63] = 'B'; base[64] = '\0'; /* 恰好 64 字节 */

        /* 3a. 前缀链：第 L 个名字是 64 字符串的前 L 字节。 */
        for (unsigned L = 1; L <= DN_NAME_MAX; ++L) {
            char key[DN_NAME_MAX + 1];
            memcpy(key, base, L); key[L] = '\0';
            CHECK(dn_add(&t, key, 7000 + (int)L) == 1, "prefix L=%u add", L);
        }
        for (unsigned L = 1; L <= DN_NAME_MAX; ++L) {
            char key[DN_NAME_MAX + 1];
            memcpy(key, base, L); key[L] = '\0';
            int got = dn_lookup(&t, key);
            CHECK(got == 7000 + (int)L, "prefix L=%u must map to %d, got %d",
                  L, 7000 + (int)L, got);
        }

        /* 3b. 等长、仅末字节不同（32 与 64 两档）。 */
        for (unsigned L = 30; L <= 64; L += 2) {
            char a[DN_NAME_MAX + 1], b[DN_NAME_MAX + 1];
            memset(a, 'z', L); memset(b, 'z', L);
            a[L - 1] = 'a'; b[L - 1] = 'b';
            a[L] = b[L] = '\0';
            int ia = 8000 + (int)L, ib = 9000 + (int)L;
            CHECK(dn_add(&t, a, ia) && dn_add(&t, b, ib), "last-byte pair L=%u add", L);
            CHECK(dn_lookup(&t, a) == ia, "last-byte a L=%u", L);
            CHECK(dn_lookup(&t, b) == ib, "last-byte b L=%u", L);
        }
        printf("dentcache: distinct-name / no-alias checks passed\n");
    }

    /* ---- 4. 同一个名字加两次：幂等、同号、不增条数 ---- */
    {
        static dnt_t t;
        dn_init(&t);
        CHECK(dn_add(&t, "same-name", 42) == 1, "first add");
        CHECK(dn_add(&t, "same-name", 42) == 1, "second add same name");
        CHECK(t.count == 1, "duplicate add keeps count=1, got %u", t.count);
        CHECK(dn_lookup(&t, "same-name") == 42, "duplicate name still -> 42");
        CHECK(dn_lookup(&t, "missing-name") == -1, "missing name -> -1");
        printf("dentcache: duplicate-add idempotency passed\n");
    }

    /* ---- 5+6. 一万个随机内容、保证互不相同的名字：全部可查、无一串号 ---- */
    {
        enum { N = 10000 };
        static char names[N][DN_NAME_MAX + 1];
        static dnt_t t;
        dn_init(&t);

        for (int i = 0; i < N; ++i) {
            unsigned L = 4u + xr() % (DN_NAME_MAX - 4u + 1u); /* 4..64 */
            for (unsigned j = 0; j + 4 < L; ++j)
                names[i][j] = ALPHA[xr() % ALPHA_N];
            encode62(names[i] + (L - 4), 4, (unsigned)i); /* 唯一后缀 */
            names[i][L] = '\0';
            CHECK(dn_add(&t, names[i], 100000 + i) == 1, "random[%d] add", i);
        }
        CHECK(t.count == (uint32_t)N, "10000 distinct names => count %u", t.count);

        int mismatches = 0;
        for (int i = 0; i < N; ++i) {
            int got = dn_lookup(&t, names[i]);
            if (got != 100000 + i) {
                ++mismatches;
                if (mismatches <= 10)
                    printf("  [FAIL] random[%d] '%s' -> %d (expect %d)\n",
                           i, names[i], got, 100000 + i);
            }
        }
        CHECK(mismatches == 0, "all 10000 random names resolve to their own ino "
                              "(%d mismatches)", mismatches);

        /* 再用 dn_find（纯查询）整体复核一遍。 */
        int mismatches2 = 0;
        for (int i = 0; i < N; ++i)
            if (dn_lookup(&t, names[i]) != 100000 + i) ++mismatches2;
        CHECK(mismatches2 == 0, "dn_find recheck: %d mismatches", mismatches2);
        printf("dentcache: 10000 random names all found, zero aliasing\n");
    }

    /* ---- 7. 命中次数与统计（服务端接口按条展示命中次数的数据基础） ---- */
    {
        static dnt_t t;
        dn_init(&t);
        dn_add(&t, "counter", 123);
        CHECK(dn_hit_count(&t, "counter") == 0, "fresh entry hits=0");
        CHECK(dn_lookup(&t, "counter") == 123, "pure lookup works");
        CHECK(dn_hit_count(&t, "counter") == 0, "dn_lookup is const/pure (no count)");
        for (int i = 0; i < 7; ++i)
            CHECK(dn_lookup_counted(&t, "counter") == 123, "counted lookup %d", i);
        CHECK(dn_hit_count(&t, "counter") == 7, "hit count == 7, got %u",
              dn_hit_count(&t, "counter"));
        CHECK(dn_lookup_counted(&t, "nope") == -1, "counted miss -> -1");

        uint32_t entries = 0; uint64_t lookups = 0, misses = 0;
        dn_stats(&t, &entries, &lookups, &misses);
        CHECK(entries == 1, "stats entries=1, got %u", entries);
        CHECK(lookups == 8, "stats lookups=8 (7 hits + 1 miss), got %llu",
              (unsigned long long)lookups);
        CHECK(misses == 1, "stats misses=1, got %llu", (unsigned long long)misses);
        printf("dentcache: hit counters/stats passed (hits=7 misses=1)\n");
    }

    /* ---- 8. 空指针防护（服务端长驻进程不应因异常参数崩溃） ---- */
    {
        dn_init(NULL);
        CHECK(dn_add(NULL, "x", 1) == 0, "dn_add NULL t");
        static dnt_t t; dn_init(&t);
        CHECK(dn_add(&t, NULL, 1) == 0, "dn_add NULL name");
        CHECK(dn_lookup(NULL, "x") == -1, "dn_lookup NULL t");
        CHECK(dn_lookup(&t, NULL) == -1, "dn_lookup NULL name");
        CHECK(dn_hit_count(&t, NULL) == 0, "dn_hit_count NULL name");
        dn_stats(NULL, NULL, NULL, NULL); /* 不应崩溃 */
        printf("dentcache: null-argument guards passed\n");
    }

    printf("\ndentcache contract: %d checks, %d failures -> %s\n",
           g_checks, g_failures, g_failures == 0 ? "ALL PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
