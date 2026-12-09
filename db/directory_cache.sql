-- =====================================================================
-- 目录缓存表（SQLite）—— 服务端文件路径目录项缓存的持久化表
--
-- 对应内存组件 include/dentcache.h（dn_*）：
--   * name 为目录项名字，契约长度 1..64 字节，按完整字符串精确匹配；
--     历史缺陷是 C 侧用 char[32] + strncpy(...,31) 截断，
--     导致 32 字符名字没有终止符、查询全部未命中。
--     这里用 TEXT PRIMARY KEY 且 CHECK 长度 <= 64，数据库层不再有
--     任何 32 字节截断；长度下限 1 与 C 契约一致。
--   * ino 是名字对应的节点号；
--   * hit_count 是该条目的累计命中次数，由服务端查询接口递增，
--     前端 / 接口按每条记录展示（“前端按接口显示每条的命中次数”）。
--
-- 服务端启动时把本表全量载入内存 dnt_t 哈希缓存；
-- 写入走“同名幂等”（INSERT OR IGNORE，保留首次节点号），
-- 查询命中时 UPDATE hit_count = hit_count + 1。
--
-- MySQL 等价 DDL 见 directory_cache_mysql.sql。
-- =====================================================================

CREATE TABLE IF NOT EXISTS directory_cache (
    name       TEXT    NOT NULL PRIMARY KEY
                   CHECK (length(name) BETWEEN 1 AND 64),
    ino        INTEGER NOT NULL,
    hit_count  INTEGER NOT NULL DEFAULT 0
                   CHECK (hit_count >= 0),
    created_ms INTEGER NOT NULL,
    updated_ms INTEGER NOT NULL
);

-- 按节点号反查/审计用。
CREATE INDEX IF NOT EXISTS idx_directory_cache_ino
    ON directory_cache(ino);

-- 命中次数排行（前端“每条命中次数”列表的常用排序）。
CREATE INDEX IF NOT EXISTS idx_directory_cache_hits
    ON directory_cache(hit_count DESC);
