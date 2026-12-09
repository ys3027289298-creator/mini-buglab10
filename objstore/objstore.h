#ifndef OBJSTORE_H
#define OBJSTORE_H

#include <stddef.h>

/* 极简对象存储：本地文件系统后端，提供与对象存储一致的 bucket/key 语义。
 * 对象落在 <root>/<bucket>/<key>；key 视为扁平对象名（允许 '/' 分层，
 * 但禁止绝对路径与 ".." 段），写入采用临时文件 + rename 原子替换。
 * 无外部服务依赖，clone 后即可跑；换成 S3 后端时只需保持这组接口。 */

typedef struct {
    char root[512];
} os_store_t;

int  os_init(os_store_t *s, const char *root);

/* 写入对象（覆盖同名对象）。成功返回 0，失败返回 -1。 */
int  os_put(const os_store_t *s, const char *bucket, const char *key,
            const void *data, size_t len);

/* 读取对象。cap 为 buf 容量；*out_len 回传对象长度（可为 NULL）。
 * 缓冲区不足返回 -2；其他失败返回 -1。 */
int  os_get(const os_store_t *s, const char *bucket, const char *key,
            void *buf, size_t cap, size_t *out_len);

/* bucket 内普通对象数（递归统计）；出错返回 -1。 */
long os_count(const os_store_t *s, const char *bucket);

int  os_exists(const os_store_t *s, const char *bucket, const char *key);

#endif /* OBJSTORE_H */
