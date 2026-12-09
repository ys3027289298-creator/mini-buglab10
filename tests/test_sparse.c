#include <stdio.h>
#include <assert.h>
#include "sparse.h"

int main(void) {
    sp_t f;
    sp_init(&f);
    sp_write(&f, 0, 100);
    sp_write(&f, 1000000, 100);
    long blocks = sp_alloc_blocks(&f, 4096);
    printf("sparse: size=%ld alloc_bytes=%ld blocks=%ld (expect 2 blocks)\n",
           sp_size(&f), sp_alloc_bytes(&f), blocks);

    /* 验收①：逻辑大小按最高写入位置算（含空洞）。 */
    assert(sp_size(&f) == 1000100);
    /* 验收②④：占用只算实际写到的页，空洞不占盘 -> 两个 4KiB 块。 */
    assert(blocks == 2);
    /* 实际写到 200 字节，按 512B 子槽取整为两个子槽。 */
    assert(sp_alloc_bytes(&f) == 2 * SP_SUB);
    /* 验收③：空洞读到零，数据区读到非零。 */
    unsigned char b = 1;
    sp_read(&f, 500000, &b, 1);
    assert(b == 0);
    sp_read(&f, 0, &b, 1);
    assert(b != 0);
    /* 同块补写不应再涨占用。 */
    long before = sp_alloc_blocks(&f, 4096);
    sp_write(&f, 200, 10);
    assert(sp_alloc_blocks(&f, 4096) == before);
    printf("sparse: all assertions passed\n");
    return 0;
}
