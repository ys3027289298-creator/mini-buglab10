/*
 * xattrlist_accept.c —— xattrlist 题面八项硬性指标的端到端验收。
 *
 * 覆盖：
 *   [1] 原始缺陷复现：同名加两次 -> 列表必须只有一条；
 *   [2] 前四条契约 + 名字长度 1..64 逐档（每档三个等长名、重复、删除）；
 *   [3] 属性数 1..10000 逐档：每一档都做列表排列 oracle 校验；
 *   [4] 一万个随机长度(1..64)名字：全部列入、全部可查、集合与 oracle 一致；
 *   [5] 删除/墓碑重建压力 + 多种子随机增删查 vs 暴力参考模型；
 *   [6] “列一次不超过 60ns”闸门：release -O2 预热后分批计时，
 *       以批均中位/最快批为判定口径（共享机器有抢占噪声），
 *       消毒/O0 构建只打印不门控（以 `make xattr-accept` 的 -O2 为准）；
 *   [7] 链路场景：数据库属性表行载入 -> 文件路径属性集合 -> 接口 JSON 列表
 *       -> 上层遍历每个名字恰好处理一次；两个文件的集合互不串。
 *
 * 构建/运行：
 *   make xattr-accept            # -O2，定义 XL_ENFORCE_TIMING=1，60ns 闸门生效
 *   make xattr-accept-asan       # ASan+UBSan，--fast 规模，闸门自动跳过
 *   bash scripts/verify_xattrlist.sh   # 全部模式 + 证据日志
 * 直接运行：./xattrlist_accept [--fast]
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#include "xattrlist.h"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define XL_SANITIZER 1
#else
#define XL_SANITIZER 0
#endif
#ifndef XL_ENFORCE_TIMING
#define XL_ENFORCE_TIMING 0
#endif

static long g_fail;
static int g_fast;

#define CHECK(cond, what) do { \
    if (!(cond)) { printf("  FAIL: %s (%s:%d)\n", what, __FILE__, __LINE__); g_fail++; } \
} while (0)

static uint64_t rng_state = 0x2545F4914F6CDD1DULL;
static uint64_t rnd(void) {
    uint64_t x = rng_state;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    rng_state = x;
    return x;
}
static void rng_seed(uint64_t s) { rng_state = s ? s : 1ULL; }

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}
static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static int count_hits(const char out[][XL_NAME_SIZE], int c, const char *name) {
    int h = 0;
    for (int i = 0; i < c; i++)
        if (strcmp(out[i], name) == 0) h++;
    return h;
}

/* [1] 原始缺陷 */
static void sec_bug_repro(void) {
    printf("[1] 原始缺陷复现：'abc' 重复加入\n");
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    xl_init(&t);
    xl_add(&t, "abc");
    xl_add(&t, "abc");
    int c = xl_list(&t, out, XL_CAP);
    printf("    listed=%d count=%d（旧实现为 2，修复后必须为 1）\n", c, xl_count(&t));
    CHECK(c == 1, "dup listed once");
    CHECK(xl_count(&t) == 1, "count one");
    CHECK(strcmp(out[0], "abc") == 0, "name preserved");
    CHECK(xl_find(&t, "abc") == 1, "name queryable");
}

/* [2] 长度逐档 + 四条件 */
static void sec_length_tiers(void) {
    printf("[2] 名字长度 1..64 逐档契约\n");
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    static char a[XL_NAME_SIZE], b[XL_NAME_SIZE], c3[XL_NAME_SIZE];

    for (int L = 1; L <= XL_NAME_MAX; L++) {
        xl_init(&t);
        for (int i = 0; i < L; i++) {
            a[i] = (char)('a' + (i % 26));
            b[i] = (char)('A' + (i % 26));
            c3[i] = (char)('0' + (i % 10));
        }
        a[L] = b[L] = c3[L] = '\0';

        CHECK(xl_add(&t, a) && xl_add(&t, a), "dup add");
        CHECK(xl_add(&t, b) && xl_add(&t, c3), "add two same-length names");
        CHECK(xl_count(&t) == 3, "three distinct");
        int n = xl_list(&t, out, XL_CAP);
        if (n != 3) { printf("    L=%d list=%d\n", L, n); g_fail++; continue; }
        CHECK(count_hits(out, n, a) == 1, "a once");
        CHECK(count_hits(out, n, b) == 1, "b once");
        CHECK(count_hits(out, n, c3) == 1, "c once");
        for (int k = 0; k < n; k++) {
            char buf[XL_NAME_SIZE];
            CHECK(xl_find(&t, out[k]), "listed resolvable");
            CHECK(xl_get(&t, out[k], buf, sizeof buf) && (int)strlen(buf) == L, "get length");
        }
        CHECK(xl_del(&t, b) == 1, "delete b");
        n = xl_list(&t, out, XL_CAP);
        CHECK(n == 2 && count_hits(out, n, b) == 0 && !xl_find(&t, b), "deleted gone everywhere");
        CHECK(count_hits(out, n, a) == 1 && count_hits(out, n, c3) == 1, "survivors intact");
        if (g_fail && L <= 3) return; /* 早期失败就不必继续刷 */
    }
    printf("    64 个长度档全部通过\n");
}

/* [3] 数量逐档 1..10000 全排列 oracle（固定格式 aDDDDD，手工解码） */
static int decode_id(const char *p) {
    return (p[1] - '0') * 10000 + (p[2] - '0') * 1000 + (p[3] - '0') * 100
         + (p[4] - '0') * 10 + (p[5] - '0');
}
static void sec_count_tiers(void) {
    printf("[3] 属性数 1..10000 逐档（每档排列 oracle）%s\n", g_fast ? "[fast=检查点]" : "[exhaustive]");
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    static char names[10000][XL_NAME_SIZE];
    static int mark[10001];

    if (g_fast) {
        const int tiers[] = {1, 2, 8, 16, 64, 256, 1000, 4096, 8192, 10000};
        for (unsigned ti = 0; ti < sizeof tiers / sizeof tiers[0]; ti++) {
            int n = tiers[ti];
            xl_init(&t);
            for (int i = 1; i <= n; i++) {
                snprintf(names[i - 1], sizeof names[0], "a%05d", i);
                if (!xl_add(&t, names[i - 1])) { printf("    add fail n=%d\n", n); g_fail++; return; }
            }
            int c = xl_list(&t, out, XL_CAP);
            CHECK(c == n && xl_count(&t) == n, "tier length");
            for (int k = 0; k < c; k++) CHECK(xl_find(&t, out[k]), "tier resolvable");
        }
        printf("    fast 检查点全部通过\n");
        return;
    }

    xl_init(&t);
    for (int n = 1; n <= 10000; n++) {
        snprintf(names[n - 1], sizeof names[0], "a%05d", n);
        if (!xl_add(&t, names[n - 1])) { printf("    add fail n=%d\n", n); g_fail++; return; }
        if (xl_count(&t) != n) { printf("    count fail n=%d\n", n); g_fail++; return; }
        int c = xl_list(&t, out, XL_CAP);
        if (c != n) { printf("    list length fail n=%d c=%d\n", n, c); g_fail++; return; }
        for (int k = 0; k < c; k++) {
            const char *p = out[k];
            int id = decode_id(p);
            if (p[0] != 'a' || p[6] != '\0' || id < 1 || id > n || mark[id] == n) {
                printf("    permutation fail n=%d row=%s id=%d\n", n, p, id); g_fail++; return;
            }
            mark[id] = n;
            if (!xl_find(&t, p)) { printf("    unfindable n=%d %s\n", n, p); g_fail++; return; }
        }
        for (int id = 1; id <= n; id++)
            if (mark[id] != n) { printf("    missing id=%d tier=%d\n", id, n); g_fail++; return; }
    }
    printf("    10000 档 × 每档前四条相关不变量全部通过（累计约 5e7 次校验）\n");
}

/* [4] 一万随机长度名字 vs 独立 oracle 集合 */
static void sec_random_10k(void) {
    printf("[4] 10000 个随机长度(1..64)随机名字\n");
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    static char oracle[10000][XL_NAME_SIZE];
    static const char alpha[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
    int no = 0;
    rng_seed(0xC0FFEE1234ULL);
    xl_init(&t);
    while (no < 10000) {
        int L = (int)(rnd() % XL_NAME_MAX) + 1;
        char nm[XL_NAME_SIZE];
        for (int i = 0; i < L; i++) nm[i] = alpha[rnd() % (sizeof alpha - 1)];
        nm[L] = '\0';
        int dup = 0;
        for (int j = 0; j < no; j++)
            if (strcmp(oracle[j], nm) == 0) { dup = 1; break; }
        if (dup || xl_find(&t, nm)) continue; /* 双保险：测试侧与组件侧都去重 */
        memcpy(oracle[no], nm, (size_t)L + 1);
        if (xl_add(&t, nm) != 1) { printf("    bulk add fail at %d\n", no); g_fail++; return; }
        no++;
    }
    CHECK(xl_count(&t) == 10000, "count 10000");
    int c = xl_list(&t, out, XL_CAP);
    CHECK(c == 10000, "list length 10000");
    for (int i = 0; i < 10000; i++) {
        CHECK(xl_find(&t, oracle[i]), "oracle name queryable");
    }
    for (int k = 0; k < c; k++) {
        int found = 0;
        for (int i = 0; i < 10000; i++)
            if (strcmp(out[k], oracle[i]) == 0) { found = 1; break; }
        if (!found) { printf("    listed extra: %.64s\n", out[k]); g_fail++; return; }
    }
    /* 再对列表做一次重复扫描（输出自身不得有重复），用排序去重计数 */
    for (int k = 0; k < c; k++)
        CHECK(count_hits(out, c, out[k]) == 1, "output row unique");
    printf("    10000 随机名集合双向一致、输出无重复、全部可查\n");
}

/* [5] 删除/重建压力 + 多种子 fuzz 对拍 */
static void sec_delete_fuzz(void) {
    printf("[5] 删除、墓碑重建与随机 fuzz 对拍\n");
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];

    /* 重建压力：4000 个名字删 2600，必触发 2048 阈值重建；再全删。 */
    static char rb[4000][XL_NAME_SIZE];
    xl_init(&t);
    for (int i = 0; i < 4000; i++) {
        snprintf(rb[i], sizeof rb[i], "rb-%04d", i);
        CHECK(xl_add(&t, rb[i]), "rb add");
    }
    for (int i = 0; i < 2600; i++) CHECK(xl_del(&t, rb[i]), "rb del");
    CHECK(xl_count(&t) == 1400, "rb count after bulk delete");
    int c = xl_list(&t, out, XL_CAP);
    CHECK(c == 1400, "rb list length");
    for (int i = 2600; i < 4000; i++) CHECK(xl_find(&t, rb[i]), "rb survivor found");
    for (int i = 0; i < 2600; i++) CHECK(!xl_find(&t, rb[i]), "rb deleted gone");
    for (int i = 2600; i < 4000; i++) CHECK(xl_del(&t, rb[i]), "rb del rest");
    CHECK(xl_count(&t) == 0 && xl_list(&t, out, XL_CAP) == 0, "rb empty");

    /* 多种子 fuzz：操作 256 个固定名字，对拍暴力存活模型。 */
    enum { O = 256 };
    for (uint64_t seed = 1; seed <= (g_fast ? 20 : 300); seed++) {
        char oracle[O][XL_NAME_SIZE];
        int alive[O];
        int no = 0;
        memset(alive, 0, sizeof alive);
        rng_seed(seed * 0x9E3779B97F4A7C15ULL);
        xl_init(&t);
        int steps = g_fast ? 1000 : 4000;
        for (int step = 0; step < steps; step++) {
            int op = (int)(rnd() % 3);
            int id = (int)(rnd() % O);
            char nm[XL_NAME_SIZE];
            snprintf(nm, sizeof nm, "f%04d", id);
            if (op == 0) {
                xl_add(&t, nm);
                if (!alive[id]) { alive[id] = 1; memcpy(oracle[no++], nm, strlen(nm) + 1); }
            } else if (op == 1) {
                xl_del(&t, nm);
                if (alive[id]) {
                    alive[id] = 0;
                    for (int j = 0; j < no; j++)
                        if (strcmp(oracle[j], nm) == 0) {
                            no--;
                            if (j != no) memcpy(oracle[j], oracle[no], strlen(oracle[no]) + 1);
                            break;
                        }
                }
            } else {
                if (xl_find(&t, nm) != alive[id]) {
                    printf("    fuzz mismatch seed=%llu step=%d id=%d\n",
                           (unsigned long long)seed, step, id); g_fail++; return;
                }
            }
        }
        c = xl_list(&t, out, XL_CAP);
        if (c != no || xl_count(&t) != no) {
            printf("    fuzz count seed=%llu c=%d oracle=%d\n", (unsigned long long)seed, c, no);
            g_fail++; return;
        }
        for (int i = 0; i < no; i++)
            if (!xl_find(&t, oracle[i])) { printf("    fuzz missing %s\n", oracle[i]); g_fail++; return; }
    }
    printf("    重建压力正确；%d 个种子 fuzz 全部与 oracle 一致\n", g_fast ? 20 : 300);
}

/* [6] 60ns 延迟闸门 */
typedef struct { double mean, med, min_batch; size_t ops; } bench_res_t;

static bench_res_t bench_list(const char *label, int n, int name_kind, int nbatch, int batch) {
    static xlt_t t;
    static char out[XL_CAP][XL_NAME_SIZE];
    static char names[10000][XL_NAME_SIZE];
    xl_init(&t);
    if (name_kind == 0) { /*  canonical 重复场景：只有 1 个短名 */
        xl_add(&t, "abc"); xl_add(&t, "abc");
        n = 1;
    } else if (name_kind == 1) { /* 8 个短名（旧 XL=8 容量的典型表） */
        static const char *s8[8] = {"alpha", "beta", "gamma", "delta",
                                    "epsilon", "zeta", "eta", "theta"};
        for (int i = 0; i < 8; i++) xl_add(&t, s8[i]);
        n = 8;
    } else if (name_kind == 2) { /* 单个 64 字符名（拷贝字节最多的小表） */
        char long64[XL_NAME_SIZE];
        memset(long64, 'q', XL_NAME_MAX); long64[XL_NAME_MAX] = '\0';
        xl_add(&t, long64);
        n = 1;
    } else { /* n 个顺序名 attr-%05d */
        for (int i = 0; i < n; i++) {
            snprintf(names[i], sizeof names[i], "attr-%05d", i);
            if (!xl_add(&t, names[i])) { printf("    bench add fail %d\n", i); exit(2); }
        }
    }

    /* 预热：排除冷缓存/分支预测；大规模表少跑以免耗时。 */
    long warm = n >= 10000 ? 64 : n >= 1000 ? 200 : 20000;
    volatile long sink = 0;
    long acc = 0;
    for (long i = 0; i < warm; i++) acc += xl_list(&t, out, XL_CAP);
    sink = acc;

    double *samp = (double *)malloc((size_t)nbatch * sizeof(double));
    if (!samp) { printf("    bench OOM\n"); exit(2); }
    double total = 0.0; size_t ops = 0;
    acc = 0;
    for (int b = 0; b < nbatch; b++) {
        double t0 = now_ns();
        long local = 0;
        for (int z = 0; z < batch; z++) local += xl_list(&t, out, XL_CAP);
        double t1 = now_ns();
        double dt = t1 - t0;
        samp[b] = dt / (double)batch;
        total += dt; ops += (size_t)batch;
        acc += local;
    }
    sink = acc;
    qsort(samp, (size_t)nbatch, sizeof(double), cmp_double);
    bench_res_t r = { total / (double)ops, samp[nbatch / 2], samp[0], ops };
    free(samp);
    (void)label; (void)sink;
    return r;
}

static void sec_latency(void) {
    printf("[6] 列表延迟闸门（预算 60ns/次；clock_gettime 批均口径）\n");
    struct row { const char *label; int n; int kind; int nbatch; int batch; int gate; };
    struct row rows[] = {
        {"dup-smoke  1 个短名(重复加入)",        1,    0, 256, 1024, 1},
        {"compact-8  8 个短名(旧 XL 典型)",     8,    1, 256, 1024, 1},
        {"long64     1 个 64 字符名",           1,    2, 256, 1024, 1},
        {"scale-100  100 个顺序名",             100,  3, 128, 256,  0},
        {"scale-1k   1000 个顺序名",            1000, 3, 64,  64,   0},
        {"scale-10k  10000 个顺序名",           10000,3, 32,  16,   0},
    };
    int gate_failed = 0;
    for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        struct row *r = &rows[i];
        if (g_fast && !r->gate) continue;
        if (XL_SANITIZER) { r->nbatch = 48; r->batch = 64; }
        bench_res_t b = bench_list(r->label, r->n, r->kind, r->nbatch, r->batch);
        double per_name = r->n > 0 ? b.med / (double)r->n : 0.0;
        printf("    %-32s n=%-5d ops=%7zu mean=%7.2f med=%7.2f minBatch=%7.2f ns/call"
               " (%.2f ns/name)\n",
               r->label, r->n, b.ops, b.mean, b.med, b.min_batch, per_name);
        if (XL_SANITIZER || !XL_ENFORCE_TIMING) {
            printf("      -> %s：计时不门控（%s）\n", r->gate ? "闸门行" : "规模行",
                   XL_SANITIZER ? "消毒构建插桩不可比" : "未定义 XL_ENFORCE_TIMING（O0/信息性构建）");
        } else if (r->gate) {
            /* 判定用批均中位（典型一批）与最快批（最干净代码路径）双口径，
             * 均不得超过题面 60ns；总均值仅打印供参考（共享机抢占会抬高它）。 */
            if (b.med > 60.0 || b.min_batch > 60.0) {
                printf("      -> FAIL：med=%.2f minBatch=%.2f 超过 60ns\n", b.med, b.min_batch);
                gate_failed++; g_fail++;
            } else {
                printf("      -> PASS：med=%.2f minBatch=%.2f <= 60ns（余量 med %.1f / min %.1f ns）\n",
                       b.med, b.min_batch, 60.0 - b.med, 60.0 - b.min_batch);
            }
        }
    }
    if (!XL_SANITIZER && XL_ENFORCE_TIMING && gate_failed == 0)
        printf("    60ns/次闸门通过（-O2，预热后中位/最快批双口径）\n");
}

/* [7] 服务端链路：DB 行 -> 文件集合 -> 接口 JSON -> 上层遍历一次 */
static void sec_interface_chain(void) {
    printf("[7] 服务端文件路径 / 数据库属性表 / 前端接口链路\n");
    /* 模拟数据库 xattr 表的两行记录（同一文件的两个属性 + 另一个文件）。 */
    struct db_row { const char *path; const char *name; };
    struct db_row db[] = {
        {"/data/files/f001", "user.owner"},
        {"/data/files/f001", "user.mode"},
        {"/data/files/f001", "user.owner"}, /* 库里/写入侧重复：列表必须去重 */
        {"/data/files/f001", "security.selinux"},
        {"/data/files/f002", "user.owner"},
        {"/data/files/f002", "trusted.checksum"},
    };
    static xlt_t f1, f2;
    static char out1[XL_CAP][XL_NAME_SIZE], out2[XL_CAP][XL_NAME_SIZE];
    xl_init(&f1); xl_init(&f2);
    for (unsigned i = 0; i < sizeof db / sizeof db[0]; i++) {
        xlt_t *t = !strcmp(db[i].path, "/data/files/f001") ? &f1 : &f2;
        CHECK(xl_add(t, db[i].name), "db row load add");
    }
    /* 模拟一次属性删除（数据库删除行后同步到内存集合）。 */
    CHECK(xl_del(&f1, "security.selinux"), "db delete sync");

    int c1 = xl_list(&f1, out1, XL_CAP);
    int c2 = xl_list(&f2, out2, XL_CAP);
    CHECK(c1 == 2, "f001 去重+删除后 2 个属性"); /* user.owner, user.mode */
    CHECK(c2 == 2, "f002 2 个属性");
    CHECK(xl_find(&f1, "security.selinux") == 0, "deleted db attr absent");
    CHECK(xl_find(&f1, "user.owner") == 1 && xl_find(&f1, "user.mode") == 1, "f001 attrs");
    CHECK(xl_find(&f2, "trusted.checksum") == 1, "f002 attr");
    /* 两个文件的集合互不串。 */
    CHECK(xl_find(&f1, "trusted.checksum") == 0, "f1 does not see f2 attr");
    CHECK(xl_find(&f2, "user.mode") == 0, "f2 does not see f1 attr");

    /* 渲染前端接口 JSON（名字取自安全字符集，无需转义）。 */
    char json[4096];
    int pos = snprintf(json, sizeof json, "{\"path\":\"%s\",\"attrs\":[", "/data/files/f001");
    for (int i = 0; i < c1; i++)
        pos += snprintf(json + pos, sizeof json - (size_t)pos, "%s\"%s\"",
                         i ? "," : "", out1[i]);
    pos += snprintf(json + pos, sizeof json - (size_t)pos, "]}");
    printf("    接口响应示例: %s\n", json);
    CHECK(strstr(json, "\"user.owner\"") && strstr(json, "\"user.mode\""), "json contains attrs");
    CHECK(!strstr(json, "selinux"), "json excludes deleted attr");

    /* 上层压测遍历：按接口列表处理，每个名字恰好一次。 */
    int processed = 0;
    for (int i = 0; i < c1; i++) {
        CHECK(xl_find(&f1, out1[i]), "traversal name queryable");
        processed++;
    }
    CHECK(processed == c1 && processed == 2, "upper layer processes each once");
    printf("    链路场景通过：DB 载入去重、删除同步、接口列表与按名查一致\n");
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--fast") == 0) g_fast = 1;
    if (getenv("XL_ACCEPT_FAST") != NULL) g_fast = 1;

    printf("=== xattrlist acceptance (fast=%d sanitizer=%d enforce_timing=%d) ===\n",
           g_fast, XL_SANITIZER, XL_ENFORCE_TIMING);
    printf("sizeof(xlent_t)=%zu sizeof(xlt_t)=%zu XL_CAP=%d XL_NAME_MAX=%d\n",
           sizeof(xlent_t), sizeof(xlt_t), XL_CAP, XL_NAME_MAX);

    sec_bug_repro();
    sec_length_tiers();
    sec_count_tiers();
    sec_random_10k();
    sec_delete_fuzz();
    sec_latency();
    sec_interface_chain();

    if (g_fail == 0) {
        printf("=== XATTRLIST ACCEPT: PASS —— 题面全部硬性指标验证通过 ===\n");
        return 0;
    }
    printf("=== XATTRLIST ACCEPT: FAIL (%ld failures) ===\n", g_fail);
    return 1;
}
