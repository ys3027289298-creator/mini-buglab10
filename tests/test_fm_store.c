#include <stdio.h>
#include <string.h>
#include "fiemap.h"
#include "fmstore.h"
#include "check.h"

/*
 * 端到端：区间映射在服务端读路径上，物理介质里写的内容必须与偏移一致。
 *
 * 场景复刻报告：M=2000 个相邻小区间（每段 37 字节），每段有独立物理块
 * 与可辨识的内容模式；接缝批次偏移 j*37 经修复后的读路径必须读到
 * 后一段 j 写入的首字节。另用旧的闭区间选择逻辑对照，证明旧路径会取到
 * 前一段物理块、内容对不上。再验证跨接缝的连续范围读与空洞报错。
 */

#define M 2000
#define SEGLEN 37
#define BLK 4096
#define VOL_BLOCKS 2200   /* phys 从 100 起，最大 100+M-1=2099 */

/* 第 i 段第 k 个字节的写入模式（每段不同，错段必错内容）。 */
static unsigned char pat_byte(int i, int k) {
    return (unsigned char)((i * 7 + k * 5 + 0x11) & 0xff);
}

/* 旧缺陷选择：闭区间顺序扫描，返回接缝处被误判的段下标（-1 无）。 */
static int legacy_pick(const fmt_t *t, long off) {
    for (size_t i = 0; i < t->n; i++) {
        const fment_t *e = &t->e[i];
        if (off >= e->start && off <= e->start + e->len) return (int)i;
    }
    return -1;
}

int main(void) {
    fmvolume_t vol;
    CHECK(fm_vol_init(&vol, (size_t)VOL_BLOCKS * BLK, BLK) == 1);

    fmt_t m;
    fm_init(&m);
    CHECK(fm_reserve(&m, M) == 1);
    for (int i = 0; i < M; i++)
        CHECK(fm_add(&m, (long)i * SEGLEN, SEGLEN, 100 + i) == 1); /* phys=100+i */
    CHECK(fm_build(&m) == 1);

    /* 经写路径把每段模式写入各自物理区（写路径同样走区间映射拆分）。 */
    unsigned char buf[SEGLEN];
    for (int i = 0; i < M; i++) {
        for (int k = 0; k < SEGLEN; k++) buf[k] = pat_byte(i, k);
        CHECK(fm_write_at(&vol, &m, (long)i * SEGLEN, buf, SEGLEN) == SEGLEN);
    }

    /* ---- 接缝批次：每条接缝 off=j*SEGLEN 读一个字节 ---- */
    long seam_bad = 0;
    long legacy_wrong_block = 0, legacy_content_mismatch = 0;
    for (int j = 1; j < M; j++) {
        long off = (long)j * SEGLEN;
        unsigned char got = 0;
        int rc = fm_read_byte(&vol, &m, off, &got);
        unsigned char want = pat_byte(j, 0); /* 接缝字节属于后一段 j 的第 0 字节 */
        if (rc != 0 || got != want) {
            seam_bad++;
            if (seam_bad <= 5)
                printf("  seam bad j=%d off=%ld rc=%d got=0x%02x want=0x%02x\n",
                       j, off, rc, got, want);
        }

        /* 旧逻辑对照：在同一接缝上选到前一段 j-1 的物理块 */
        int old_i = legacy_pick(&m, off);
        if (old_i == j - 1) legacy_wrong_block++;
        long old_pa = (long)(100 + (j - 1)) * BLK + 0; /* 前一段物理块首字节 */
        unsigned char old_content = vol.data[old_pa];
        if (old_content != want) legacy_content_mismatch++;
    }
    printf("  seam batch: %d seams checked, fixed-path mismatches=%ld\n", M - 1, seam_bad);
    printf("  legacy scan: selected previous block on %ld/%d seams; "
           "content differs from written seam byte on %ld seams\n",
           legacy_wrong_block, M - 1, legacy_content_mismatch);
    CHECK(seam_bad == 0);
    CHECK(legacy_wrong_block == M - 1);       /* 复现报告：接缝批读到前一段物理块 */
    CHECK(legacy_content_mismatch == M - 1);   /* 复现报告：内容与写入不一致 */

    /* ---- 单文件报告原例：两区间 + 梯度逻辑内容，跨接缝范围读 ---- */
    fmvolume_t v2;
    /* 报告原例沿用 phys=10/20，第三个段 phys=30，卷需覆盖 0..30 号块 */
    CHECK(fm_vol_init(&v2, 64 * BLK, BLK) == 1);
    fmt_t f;
    fm_init(&f);
    CHECK(fm_add(&f, 0, 100, 10) == 1);
    CHECK(fm_add(&f, 100, 100, 20) == 1);
    CHECK(fm_build(&f) == 1);

    unsigned char logical[200];
    for (int i = 0; i < 200; i++) logical[i] = (unsigned char)(i & 0xff);
    CHECK(fm_write_at(&v2, &f, 0, logical, 200) == 200);

    unsigned char out[160];
    CHECK(fm_read_at(&v2, &f, 50, out, 150) == 150); /* [50,200) 跨接缝 100 */
    CHECK(memcmp(out, logical + 50, 150) == 0);

    unsigned char seam_byte;
    CHECK(fm_read_byte(&v2, &f, 100, &seam_byte) == 0);
    CHECK(seam_byte == logical[100]); /* 接缝 100 读到的是 B 段写入的字节 0x64 */
    CHECK(seam_byte == (unsigned char)0x64);

    /* 经 API 同款读路径读接缝后 4 字节 */
    unsigned char four[4];
    CHECK(fm_read_at(&v2, &f, 100, four, 4) == 4);
    CHECK(four[0] == 100 && four[1] == 101 && four[2] == 102 && four[3] == 103);

    /* ---- 空洞范围读必须报错 ---- */
    fmt_t g;
    fm_init(&g);
    CHECK(fm_add(&g, 0, 10, 1) == 1);
    CHECK(fm_add(&g, 100, 10, 2) == 1); /* [10,100) 是空洞 */
    CHECK(fm_build(&g) == 1);
    unsigned char tmp[5];
    CHECK(fm_read_at(&v2, &g, 5, tmp, 10) == -1); /* 5..14 跨段0尾+空洞? 5..9 mapped, 10 hole */
    CHECK(fm_read_byte(&v2, &g, 50, &seam_byte) == -1);
    CHECK(fm_read_byte(&v2, &g, 100, &seam_byte) == 0); /* 后段起点仍可读 */

    fm_destroy(&g);
    fm_destroy(&f);
    fm_vol_destroy(&v2);
    fm_destroy(&m);
    fm_vol_destroy(&vol);

    if (check_fails == 0)
        printf("FM-STORE: PASS —— 接缝批 %d 条全部读到后段内容，跨接缝范围读一致，空洞报错\n", M - 1);
    CHECK_SUMMARY("fiemap-store-readpath");
}
