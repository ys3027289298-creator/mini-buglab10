#include "fiemap.h"
#include "check.h"

/*
 * 验收条件 1-4（接缝四性质）：
 *   1) 接缝上的偏移归后一个区间；
 *   2) 区间中间的偏移归自己；
 *   3) 区间之外返回找不到；
 *   4) 同一偏移查两次结果相同。
 * 同时用旧的闭区间顺序扫描实现对照，复现报告里的错误归属。
 */

typedef struct { long s, e, phys; } oldseg_t;

/* 旧实现复刻：区间按闭区间 [s, e] 判定，顺序扫描第一个命中的段。 */
static long old_closed_scan(const oldseg_t *a, int n, long off) {
    for (int i = 0; i < n; i++)
        if (off >= a[i].s && off <= a[i].e) return a[i].phys;
    return -1;
}

static void check_repeat(const fmt_t *t, long off, long expect) {
    CHECK(fm_lookup64(t, off) == expect);
    CHECK(fm_lookup64(t, off) == expect);
    CHECK(fm_lookup64(t, off) == expect);
}

int main(void) {
    /* ---- 报告中的两个区间：[0,100)->块10，[100,200)->块20 ---- */
    oldseg_t old[] = { {0, 100, 10}, {100, 200, 20} };
    CHECK(old_closed_scan(old, 2, 100) == 10); /* 旧代码：接缝归前一段（缺陷复现） */
    CHECK(old_closed_scan(old, 2, 50) == 10);

    fmt_t t;
    fm_init(&t);
    CHECK(fm_add(&t, 0, 100, 10) == 1);
    CHECK(fm_add(&t, 100, 100, 20) == 1);
    CHECK(fm_build(&t) == 1);

    check_repeat(&t, 100, 20);   /* 条件 1：接缝 100 归后段 B */
    check_repeat(&t, 0, 10);     /* 段首（非接缝，文件起点）归 A */
    check_repeat(&t, 99, 10);    /* A 的最后一个字节 */
    check_repeat(&t, 50, 10);    /* 条件 2：A 中间归 A */
    check_repeat(&t, 150, 20);   /* B 中间归 B */
    check_repeat(&t, 199, 20);   /* B 的最后一个字节 */
    check_repeat(&t, 200, -1);   /* 条件 3：表尾之外 */
    check_repeat(&t, 201, -1);
    check_repeat(&t, -1, -1);    /* 文件头之前 */
    check_repeat(&t, 1L << 40, -1);

    fment_t ent;
    CHECK(fm_find(&t, 100, &ent) == 1);
    CHECK(ent.start == 100 && ent.len == 100 && ent.phys == 20);
    fm_destroy(&t);

    /* ---- 不等长四段链：长度 10 / 1 / 1000 / 7，接缝位置各不相同 ---- */
    const long lens[4] = { 10, 1, 1000, 7 };
    const long phys[4] = { 100, 200, 300, 400 };
    long start[4];
    start[0] = 0;
    for (int i = 1; i < 4; i++) start[i] = start[i - 1] + lens[i - 1];

    fmt_t c;
    fm_init(&c);
    for (int i = 0; i < 4; i++) CHECK(fm_add(&c, start[i], lens[i], phys[i]) == 1);
    CHECK(fm_build(&c) == 1);

    for (int i = 0; i < 4; i++) {
        /* 区间内每个代表性字节（首、中、尾）都归自己 */
        CHECK(fm_lookup64(&c, start[i]) == phys[i]);                 /* 首字节 */
        CHECK(fm_lookup64(&c, start[i] + lens[i] / 2) == phys[i]);  /* 中间 */
        CHECK(fm_lookup64(&c, start[i] + lens[i] - 1) == phys[i]);   /* 尾字节 */
        /* 同一偏移两次一致 */
        long off = start[i] + lens[i] / 2;
        CHECK(fm_lookup64(&c, off) == fm_lookup64(&c, off));
    }
    for (int j = 1; j < 4; j++) {
        /* 接缝 start[j]（= 前段 end）归后段 j */
        CHECK(fm_lookup64(&c, start[j]) == phys[j]);
        CHECK(fm_lookup64(&c, start[j] - 1) == phys[j - 1]);
    }
    long total = start[3] + lens[3];
    CHECK(fm_lookup64(&c, total) == -1);       /* 整表末尾之后 */
    CHECK(fm_lookup64(&c, total + 12345) == -1);
    fm_destroy(&c);

    /* ---- 乱序添加后 build（走 qsort 路径），接缝性质不变 ---- */
    fmt_t r;
    fm_init(&r);
    CHECK(fm_add(&r, 300, 100, 30) == 1);
    CHECK(fm_add(&r, 0, 100, 10) == 1);
    CHECK(fm_add(&r, 100, 200, 20) == 1);
    CHECK(fm_build(&r) == 1);
    CHECK(fm_lookup64(&r, 100) == 20);
    CHECK(fm_lookup64(&r, 300) == 30);
    CHECK(fm_lookup64(&r, 99) == 10);
    CHECK(fm_lookup64(&r, 299) == 20); /* [100,300) 的最后字节归中段 */
    CHECK(fm_lookup64(&r, 400) == -1);
    fm_destroy(&r);

    CHECK_SUMMARY("fiemap-seam");
}
