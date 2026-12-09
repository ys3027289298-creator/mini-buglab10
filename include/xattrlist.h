#ifndef XLATTRLIST_H
#define XLATTRLIST_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * xattrlist —— 单个服务端文件路径上的扩展属性名集合。
 *
 * 用途链路：服务端在文件路径上维护本集合 -> 属性记录落数据库属性表 ->
 * 前端按接口拿到每个文件的属性名列表。本模块只负责“属性名集合”这一层，
 * 给出与存储/接口无关的 C11 接口。
 *
 * 验收契约（题面硬性指标）：
 *   1. 同名属性只列一次：xl_add 对同名重复加入幂等，内部以名字散列去重；
 *   2. 不同名字各列一次：xl_list 返回的行数 == xl_count() == 去重后条数；
 *   3. 列出来的每个名字都能用 xl_find/xl_lookup/xl_get 按名字查到；
 *   4. xl_del 删除后该名字不再出现在 xl_list 中，也查不到；
 *   5. 一次 xl_list 的热路径为 O(存活条数) 的紧凑拷贝，去重后的小规模
 *      典型调用在 -O2 下满足 60ns 预算（见 tests/xattrlist_accept.c 闸门）；
 *   6. 容量 XL_CAP=16384，可容纳题面要求的 10000 个属性，列表长度与
 *      实际条数严格相等；
 *   7. 属性数 1..10000 逐档、名字长度 1..64 逐档均满足前三条/前四条。
 *
 * 名字约定：1..XL_NAME_MAX 个字节的非空 C 字符串（不含结尾 NUL），
 * 区分大小写；超过 64 字节或 NULL 视为非法参数。
 *
 * 存储约定：xlt_t 为定长嵌入结构（约 1.5MiB），不含动态分配，
 * 可定义为静态变量或栈变量；xl_init 清零后即可使用，无需 xl_fini，
 * 因此在 ASan/LSan 下无泄漏。内部使用开放寻址散列表（线性探测 +
 * 墓碑 + 阈值重建）保证按名查询/去重/删除均为均摊 O(1)，
 * ord[] 是紧凑的存活槽号清单，xl_list 只遍历它而不扫描整个散列数组。
 */

#define XL_NAME_MAX 64                 /* 名字最大长度（字符/字节，不含 NUL） */
#define XL_NAME_SIZE (XL_NAME_MAX + 1) /* 输出行宽：65，保证 64 字符 + NUL */
#define XL_CAP 16384                   /* 散列槽数，2 的幂；10000 条时负载率 0.61 */

/* 槽状态 */
enum { XL_SLOT_EMPTY = 0, XL_SLOT_ALIVE = 1, XL_SLOT_DEAD = 2 };

typedef struct {
    char         name[XL_NAME_SIZE]; /* 以 NUL 结尾的属性名 */
    unsigned long long hash;         /* 名字的 64 位散列；用于快速比对 */
    int          state;              /* XL_SLOT_* */
    int          len;                /* 名字字节长度 1..64 */
} xlent_t;

typedef struct {
    xlent_t e[XL_CAP]; /* 开放寻址散列表：名字 -> 槽位 */
    int     ord[XL_CAP]; /* 紧凑存活清单：依次存放 e[] 的槽号，长度 n */
    int     n;           /* 当前存活（去重后）属性数，== ord 长度 == 完整列表行数 */
    int     ndead;       /* 墓碑数（删除产生，重建时清零） */
} xlt_t;

/* 初始化（幂等：对同一结构重复调用会清空全部内容）。 */
void xl_init(xlt_t *t);

/* 加入属性名。
 * 成功（新插入或同名已存在的幂等加入）返回 1；
 * name 为 NULL、长度为 0 或超过 64，或表已达 XL_CAP 时返回 0。 */
int xl_add(xlt_t *t, const char *name);

/* 按名字查询：存在返回 1，否则返回 0。非法名字返回 0。 */
int xl_find(const xlt_t *t, const char *name);
int xl_has(const xlt_t *t, const char *name); /* xl_find 的别名 */

/* 命中时返回表内名字的只读指针（NUL 结尾），未命中/非法返回 NULL。
 * 指针在下一次会改变该槽位的操作（add 触发重建等）后可能失效。 */
const char *xl_lookup(const xlt_t *t, const char *name);

/* 把命中的名字拷贝进 buf（最多 cap 字节，含 NUL）。
 * 命中且 cap >= 名字长度+1 时返回 1；未命中、参数非法或缓冲不足返回 0。 */
int xl_get(const xlt_t *t, const char *name, char *buf, size_t cap);

/* 删除属性名：删除成功返回 1；名字非法或本就不存在返回 0。
 * 删除后列表与查询都不再包含该名字；同名可再次 xl_add 重新加入。 */
int xl_del(xlt_t *t, const char *name);
int xl_remove(xlt_t *t, const char *name); /* xl_del 的别名 */
int xl_delete(xlt_t *t, const char *name); /* xl_del 的别名 */

/* 当前存活属性条数（一次 cap 足够大的 xl_list 的返回值）。 */
int xl_count(const xlt_t *t);

/* 列出全部属性名：把存活名字依次拷贝到 out[0..]，每行容量必须为
 * XL_NAME_SIZE（即声明 char out[][XL_NAME_SIZE] 或等价的 char[65] 数组）。
 * 最多写出 min(n, cap) 行并返回行数；cap 为 out 的行数容量。
 * 输出顺序为内部紧凑清单顺序（不保证字典序），内容为集合语义：
 * 无重复、无已删除项，且每个名字都可通过 xl_find 查到。 */
int xl_list(const xlt_t *t, char out[][XL_NAME_SIZE], int cap);

#ifdef __cplusplus
}
#endif

#endif /* XLATTRLIST_H */
