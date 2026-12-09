#include "segmerge.h"

#include <limits.h>

void sg_init(sgt_t *t)
{
    if (!t)
        return;
    /* 不清空 e：sg_add 会完整写入每个新槽位的 start/len/used，
     * 合并也只遍历被插入过的 n 个槽位。 */
    t->n = 0;
}

int sg_add(sgt_t *t, long start, long len)
{
    int i;
    if (!t || t->n >= SG)
        return 0;
    if (len <= 0)
        return 0;
    /* 防护 start + len 溢出 long（验收数值远小于此，这里只保证不回绕）。 */
    if (start > LONG_MAX - len)
        return 0;

    i = t->n++;
    t->e[i].start = start;
    t->e[i].len = len;
    t->e[i].used = 1;
    return 1;
}

int sg_count(const sgt_t *t)
{
    int i, c = 0;
    if (!t)
        return 0;
    for (i = 0; i < t->n; i++)
        if (t->e[i].used)
            c++;
    return c;
}

/* 排序次序：起点升序；同起点时长度大的在前（包含关系先放外层）。 */
static int sg_less(const sgent_t *a, const sgent_t *b)
{
    if (a->start != b->start)
        return a->start < b->start;
    return a->len > b->len;
}

static void sg_swap(sgent_t *a, sgent_t *b)
{
    sgent_t tmp = *a;
    *a = *b;
    *b = tmp;
}

/* 原地堆排序，比较全是直接整数比较，没有函数指针回调开销。 */
static void sg_heap_sift(sgent_t *a, int n, int root)
{
    for (;;) {
        int left = root * 2 + 1;
        int right = left + 1;
        int best = root;
        if (left < n && sg_less(&a[best], &a[left]))
            best = left;
        if (right < n && sg_less(&a[best], &a[right]))
            best = right;
        if (best == root)
            break;
        sg_swap(&a[root], &a[best]);
        root = best;
    }
}

static void sg_sort(sgent_t *a, int n)
{
    int i;
    for (i = n / 2 - 1; i >= 0; i--)
        sg_heap_sift(a, n, i);
    for (i = n - 1; i > 0; i--) {
        sg_swap(&a[0], &a[i]);
        sg_heap_sift(a, i, 0);
    }
}

/* 已经按 sg_less 次序排好就不必再排序（写入往往按偏移顺序到达）。 */
static int sg_sorted(const sgent_t *a, int n)
{
    int i;
    for (i = 1; i < n; i++)
        if (sg_less(&a[i], &a[i - 1]))
            return 0;
    return 1;
}

/* 两条有效段的热路径：顺序无关地归并，直写结果，无循环、无函数调用。
 * 这是“合并一次 ≤ 30ns”度量的最小单元。 */
static int sg_merge_two(sgt_t *t)
{
    sgent_t *a = &t->e[0];
    sgent_t *b = &t->e[1];
    long os, ol;

    if (sg_merge_pair(a->start, a->len, b->start, b->len, &os, &ol)) {
        a->start = os;
        a->len = ol;
        a->used = 1;
        b->used = 0;
        return 1;
    }
    /* 不相接：把两行规范成起点升序，段数不变。 */
    if (a->start > b->start ||
        (a->start == b->start && a->len < b->len))
        sg_swap(a, b);
    return 0;
}

int sg_merge(sgt_t *t)
{
    int n, act, out, absorbed, i;

    if (!t)
        return 0;
    n = t->n;
    if (n <= 1)
        return 0;

    /* 验收第 1~5 条的最小场景：表里恰好两条都有效的段。 */
    if (n == 2 && t->e[0].used && t->e[1].used)
        return sg_merge_two(t);

    /* 第一步：把有效行紧凑到 e[0..act)。in-place 搬移，act <= i。 */
    act = 0;
    for (i = 0; i < n; i++) {
        if (t->e[i].used) {
            if (act != i)
                t->e[act] = t->e[i];
            act++;
        }
    }

    if (act <= 1) {
        /* 没有可合并的对象；唯一有效行留在 e[0]，其余软删除。 */
        for (i = act; i < n; i++)
            t->e[i].used = 0;
        return 0;
    }

    /* 第二步：按起点排序，保证传递相接（A-B-C 链）一次归并到底。 */
    if (!sg_sorted(t->e, act))
        sg_sort(t->e, act);

    /* 第三步：线性扫描归并，规范段原地写回前缀 e[0..out)。
     * 判定用 s > cur_end 表示存在正间隔；s == cur_end 是首尾相接，
     * 必须走合并分支（旧缺陷正是漏了这一等号）。 */
    out = 0;
    absorbed = 0;
    for (i = 0; i < act; i++) {
        long s = t->e[i].start;
        long l = t->e[i].len;
        long end = s + l;

        if (out == 0) {
            if (out != i)
                t->e[out] = t->e[i];
            out = 1;
            continue;
        }

        {
            sgent_t *cur = &t->e[out - 1];
            long cur_end = cur->start + cur->len;

            if (s > cur_end) {
                /* 正间隔：新开一段。写位置 out <= i，不会覆盖未读源行。 */
                t->e[out] = t->e[i];
                out++;
            } else {
                /* 重叠或首尾相接：并入当前段，终点取 max。 */
                if (end > cur_end)
                    cur->len = end - cur->start;
                absorbed++;
            }
        }
    }

    /* 规范结果是前 out 行（used 随搬移保持 1）；其余槽位全部软删除，
     * 这样无论调用方按 n 扫描还是按 used 计数，看到的都是同一结果。 */
    for (i = out; i < n; i++)
        t->e[i].used = 0;

    return absorbed;
}
