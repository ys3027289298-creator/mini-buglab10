/* dentdb.h —— 目录缓存表 directory_cache 的 SQLite 持久化层。
 *
 * 表结构见 db/directory_cache.sql。内存热缓存是 include/dentcache.h
 * 的 dn_* 哈希表；本模块负责把同一份 名字->节点号 落到数据库，
 * 并维护每条记录的 hit_count（前端接口展示用）。
 */
#ifndef DENTDB_H
#define DENTDB_H

#include <stdint.h>

#define DENTDB_NAME_MAX 64
#define DENTDB_ROW_MAX  8192

typedef struct dentdb dentdb_t;

typedef struct {
    char     name[DENTDB_NAME_MAX + 1];
    int      ino;
    uint64_t hit_count;
} dentdb_row_t;

/* 打开/创建数据库并建表、建索引。失败返回 -1（错误信息打到 stderr）。 */
int dentdb_open(dentdb_t **out, const char *db_path);

void dentdb_close(dentdb_t *db);

/* 同名幂等写入：名字不存在则插入（返回 1）；已存在则保留首次的
 * 节点号与命中计数（返回 0）；出错返回 -1。now_ms 为 Unix 毫秒。 */
int dentdb_upsert(dentdb_t *db, const char *name, int ino, long long now_ms);

/* 某名字命中一次：hit_count + 1、updated_ms 刷新。
 * 名字不存在返回 -1，成功返回 0。 */
int dentdb_record_hit(dentdb_t *db, const char *name, long long now_ms);

/* 取某名字的命中次数；不存在返回 -1。 */
int dentdb_get_hit(const dentdb_t *db, const char *name, uint64_t *hit_out);

/* 列出全部行（按名字排序）。最多写 cap 行；返回实际行数；
 * 若总数超过 cap，返回 cap+1 表示被截断。 */
int dentdb_list(const dentdb_t *db, dentdb_row_t *rows, int cap);

/* 表中总行数；失败返回 -1。 */
int dentdb_count(const dentdb_t *db);

#endif /* DENTDB_H */
