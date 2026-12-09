#include <stdio.h>
#include <string.h>
#include <time.h>
#include "mountpoint.h"

static int fails;
static void chk(long cond, const char *what, long got, long want) {
    if (!cond) {
        fails++;
        printf("mountpoint: FAIL %s got=%ld want=%ld\n", what, got, want);
    }
}
static long now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000L + ts.tv_nsec;
}

/* 生成长度恰为 n 的绝对路径；每三个字符插一个 '/'，不留尾斜杠。 */
static void build_len_path(char *out, int n) {
    out[0] = '/';
    for (int i = 1; i < n; i++)
        out[i] = (i % 3 == 0) ? '/' : (char)('a' + (i % 26));
    if (n >= 2 && out[n - 1] == '/')
        out[n - 1] = 'z';
    out[n] = '\0';
}

/* 32 字符路径的原始回归用例。 */
static void test_32char(void) {
    static mpt_t t;
    static char lp[40];
    char q[80];
    mp_init(&t);
    memset(lp, 'a', 32);
    lp[32] = 0;
    memcpy(q, lp, 33);
    mp_add(&t, lp, 5);
    printf("mountpoint: 32-char path find=%d (expect 5)\n", mp_find(&t, q));
    chk(mp_find(&t, q) == 5, "32-char exact", mp_find(&t, q), 5);
    chk(mp_find(&t, "/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/sub") == -1,
        "non-component prefix", mp_find(&t, "/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/sub"), -1);
    snprintf(q, sizeof q, "%s/sub", lp);
    chk(mp_find(&t, q) == 5, "32-char descendant", mp_find(&t, q), 5);
}

/* 1..64 每一档长度：可挂、挂上后下层路径找得到、重叠取最长、不误认。 */
static void test_lengths(void) {
    static mpt_t t;
    static char p[80], a[80], q[96];
    for (int n = 1; n <= MP_PATH; n++) {
        build_len_path(p, n);
        mp_init(&t);
        long t0 = now_ns();
        int added = mp_add(&t, p, n);
        long dt = now_ns() - t0;
        chk(added == 1, "mount length", n, 1);
        chk(dt <= 100000, "mount under 100us", dt, 100000);

        if (n == 1) {
            chk(mp_find(&t, "/some/where") == 1, "root descendant",
                mp_find(&t, "/some/where"), 1);
            continue;
        }
        mp_add(&t, "/", 1000); /* 更短的根挂载 */

        int slash = -1;
        for (int i = 1; i < n - 1; i++)
            if (p[i] == '/') slash = i;
        long adev = 1000;
        if (slash > 0) {
            memcpy(a, p, (size_t)slash);
            a[slash] = '\0';
            mp_add(&t, a, 5000); /* 更短的分量边界祖先 */
            adev = 5000;
        }

        chk(mp_find(&t, p) == n, "exact length mount", mp_find(&t, p), n);

        snprintf(q, sizeof q, "%s/sub", p);
        chk(mp_find(&t, q) == n, "descendant under mount", mp_find(&t, q), n);

        snprintf(q, sizeof q, "%sx", p); /* 末分量变长，不是分量边界 */
        chk(mp_find(&t, q) == adev && mp_find(&t, q) != n,
            "not mistaken for mount", mp_find(&t, q), adev);
    }
}

/* 显式重叠与相邻前缀。 */
static void test_overlap(void) {
    static mpt_t t;
    mp_init(&t);
    mp_add(&t, "/", 0);
    mp_add(&t, "/a", 1);
    mp_add(&t, "/a/b", 2);
    mp_add(&t, "/a/b/c", 3);
    mp_add(&t, "/a/b/c/d", 4);
    mp_add(&t, "/ab", 5);

    chk(mp_find(&t, "/") == 0, "root", mp_find(&t, "/"), 0);
    chk(mp_find(&t, "/a") == 1, "exact /a", mp_find(&t, "/a"), 1);
    chk(mp_find(&t, "/ab") == 5, "exact /ab", mp_find(&t, "/ab"), 5);
    chk(mp_find(&t, "/abc") == 0, "/abc not /ab", mp_find(&t, "/abc"), 0);
    chk(mp_find(&t, "/ax") == 0, "/ax not /a", mp_find(&t, "/ax"), 0);
    chk(mp_find(&t, "/a/b") == 2, "longest /a/b", mp_find(&t, "/a/b"), 2);
    chk(mp_find(&t, "/a/b/c") == 3, "longest /a/b/c", mp_find(&t, "/a/b/c"), 3);
    chk(mp_find(&t, "/a/b/c/d") == 4, "longest /a/b/c/d", mp_find(&t, "/a/b/c/d"), 4);
    chk(mp_find(&t, "/a/b/c/d/e") == 4, "deepest under d", mp_find(&t, "/a/b/c/d/e"), 4);
    chk(mp_find(&t, "/a/x") == 1, "/a/x under /a", mp_find(&t, "/a/x"), 1);
    chk(mp_find(&t, "/a/bx") == 1, "/a/bx not /a/b", mp_find(&t, "/a/bx"), 1);
    chk(mp_find(&t, "/a/b/cx") == 2, "/a/b/cx not /a/b/c", mp_find(&t, "/a/b/cx"), 2);
    chk(mp_find(&t, "/x") == 0, "/x under /", mp_find(&t, "/x"), 0);
}

/* 10000 个随机挂载点：每个可挂、可查、互不误认。 */
static unsigned long long rnd_state = 0x9e3779b97f4a7c15ULL;
static unsigned long long rnd(void) {
    unsigned long long x = rnd_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rnd_state = x;
    return x * 2685821657736338717ULL;
}
/* 首段是用序号编码的唯一标签，保证任意两条路径都不互为前缀、
 * 10000 条路径两两不同。 */
static void make_random_path(char *out, int idx, int target) {
    int v = idx;
    out[0] = '/';
    for (int j = 0; j < 4; j++) {
        out[1 + j] = (char)('a' + v % 26);
        v /= 26;
    }
    out[5] = '/';
    int prev_slash = 1;
    for (int pos = 6; pos < target; pos++) {
        if (!prev_slash && rnd() % 4 == 0) {
            out[pos] = '/';
            prev_slash = 1;
        } else {
            out[pos] = (char)('a' + (int)(rnd() % 26));
            prev_slash = 0;
        }
    }
    if (target >= 2 && out[target - 1] == '/')
        out[target - 1] = 'z';
    out[target] = '\0';
}

static void test_many(void) {
    static char paths[MP][72];
    static char q[96];
    static mpt_t t, warm;
    int over = 0;
    long max_ns = 0, total_ns = 0;

    /* 另用一个表预热内存页，正式表从空表开始计时。 */
    mp_init(&warm);
    mp_add(&warm, "/warmup", 0);
    mp_add(&warm, "/warmup2", 0);

    long t0 = now_ns();
    mp_init(&t);
    long init_ns = now_ns() - t0;

    for (int i = 0; i < MP; i++) {
        int n = 8 + (int)(rnd() % (MP_PATH - 7)); /* 8..64 */
        make_random_path(paths[i], i, n);
        t0 = now_ns();
        int ok = mp_add(&t, paths[i], i + 1);
        long dt = now_ns() - t0;
        total_ns += dt;
        if (dt > max_ns) max_ns = dt;
        if (dt > 100000) over++;
        chk(ok == 1, "bulk mount", i, 1);
    }
    chk(t.n == MP, "bulk count", t.n, MP);

    for (int i = 0; i < MP; i++) {
        chk(mp_find(&t, paths[i]) == i + 1, "bulk exact lookup",
            mp_find(&t, paths[i]), i + 1);
        snprintf(q, sizeof q, "%s/leaf", paths[i]);
        chk(mp_find(&t, q) == i + 1, "bulk descendant lookup",
            mp_find(&t, q), i + 1);
    }
    chk(mp_add(&t, "/overflow", 12345) == 0, "capacity limit",
        mp_add(&t, "/overflow", 12345), 0);

    printf("mountpoint: 10000 random mounts, init=%ld ns max add=%ld ns avg=%ld ns, "
           "%d over 100us\n",
           init_ns, max_ns, total_ns / MP, over);
    /* 表的每次挂载是定长拷贝加一次哈希，平均在微秒以下；偶发的
     * 单次超时来自操作系统抢占或缺页，占比必须极小。 */
    chk(total_ns / MP <= 2000, "average mount cost", total_ns / MP, 2000);
    chk(over <= MP / 100, "single-call spikes are rare", over, MP / 100);
}

int main(void) {
    test_32char();
    test_lengths();
    test_overlap();
    test_many();
    if (fails) {
        printf("mountpoint: %d failure(s)\n", fails);
        return 1;
    }
    printf("mountpoint: all checks passed\n");
    return 0;
}
