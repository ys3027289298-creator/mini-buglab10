#include "pflog.h"
#include "check.h"

/* 内存假对象存储：记录追加的日志对象条数与最后一条事件。 */
#define MAXOBJ 20000
typedef struct { pflog_entry_t e[MAXOBJ]; int n; } memstore_t;

static int obj_put(void *ctx, const pflog_entry_t *e) {
    memstore_t *s = ctx;
    if (s->n >= MAXOBJ) return 0;
    s->e[s->n++] = *e;
    return 1;
}
static int obj_len(void *ctx) { return ((memstore_t *)ctx)->n; }

int main(void) {
    memstore_t st; st.n = 0;
    pflog_store_t be = { obj_put, obj_len, &st };

    pflog_t l;
    CHECK(pflog_open(&l, 7, PF_4K, 100, be) == PFLOG_OK);

    for (int p = 0; p < 10; p++) CHECK(pflog_map(&l, (long)p * PF_4K) == PF_OK);
    CHECK(pflog_objects(&l) == 10);                  /* 每个新映射一个日志对象 */

    /* 同页一天内重复缺页几千次：去重命中，不产生重复日志 */
    for (int i = 0; i < 5000; i++)
        CHECK(pflog_map(&l, 3 * PF_4K + (i % 100)) == PF_DUPLICATE);
    CHECK(pflog_objects(&l) == 10);
    CHECK(st.e[0].event == PFLOG_MAP && st.e[0].pid == 7 && st.e[0].frame == 0);

    /* 回收记一条 RELEASE，再映射又记一条 MAP */
    CHECK(pflog_release(&l, 3 * PF_4K) == 1);
    CHECK(st.e[10].event == PFLOG_RELEASE);
    CHECK(pflog_map(&l, 3 * PF_4K) == PF_OK);
    CHECK(st.e[11].event == PFLOG_MAP);
    CHECK(pflog_objects(&l) == 12);

    pflog_close(&l);
    CHECK_SUMMARY("pflog-objects");
}
