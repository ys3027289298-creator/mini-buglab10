#ifndef FMAPI_H
#define FMAPI_H
#include "fiemap.h"
#include "fmstore.h"

/*
 * 前端按接口展示“每个文件占了多少区间”的 API 层（与传输无关）：
 *   GET /api/files                       -> 每个文件的区间数
 *   GET /api/files/<file_id>/intervals   -> 该文件的区间表
 *   GET /api/files/<file_id>/read?offset=N -> 经服务端读路径按偏移读内容
 * 传输层（src/fmhttp.c 的最小 HTTP/1.1 服务器）只负责收发，
 * 测试也可以直接调用 fmapi_route / 各 JSON 函数。
 */

#define FMAPI_MAX_FILES 64

typedef struct {
    long         file_id;
    fmt_t       *map;  /* 该文件的区间映射（必须已 fm_build） */
    fmvolume_t  *vol;  /* 可选：物理介质，挂了 read 接口才返回内容 */
} fmfile_t;

typedef struct {
    fmfile_t f[FMAPI_MAX_FILES];
    int      n;
} fmapi_t;

void fmapi_init(fmapi_t *a);

/* 注册一个文件；file_id 重复或表满返回 -1，成功 0。不取得所有权。 */
int  fmapi_register(fmapi_t *a, long file_id, fmt_t *map, fmvolume_t *vol);

int           fmapi_file_count(const fmapi_t *a);
int           fmapi_interval_count(const fmapi_t *a, long file_id); /* 未知 -1 */
const fmfile_t *fmapi_find(const fmapi_t *a, long file_id);

/* 以下函数返回 malloc 的 NUL 结尾 JSON，调用方 free；文件未知返回 NULL。 */
char *fmapi_files_json(const fmapi_t *a);
char *fmapi_intervals_json(const fmapi_t *a, long file_id);

/* 读接口：*status 输出 HTTP 语义状态（200/400/404），返回 JSON 字符串。 */
char *fmapi_read_json(const fmapi_t *a, long file_id, long off, int *status);

/*
 * 路由分发。target 是含 query 的原始路径（如 "/api/files/1/read?offset=100"）。
 * 返回 HTTP 状态码；*body 置为 malloc 的响应体（错误也有 JSON 体），调用方 free。
 */
int fmapi_route(const fmapi_t *a, const char *method, const char *target, char **body);

#endif /* FMAPI_H */
