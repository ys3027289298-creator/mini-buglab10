-- =====================================================================
-- 目录缓存表（MySQL 8 / MariaDB 等价 DDL）
--
-- 与 db/directory_cache.sql（SQLite）语义一致。
-- 注意：VARCHAR(64) 的 64 是“字符数”；C 组件契约按字节计 1..64，
-- 对 ASCII 目录名两者完全一致；若要按字节严格约束可改用 VARBINARY(64)
-- 并以 BINARY 排序规则保证精确比较（不要用 PAD SPACE 之外的模糊匹配）。
-- 严禁改回 CHAR(32) 或前缀索引——那正是 32 字符名字丢失的根因。
-- =====================================================================

CREATE TABLE IF NOT EXISTS `directory_cache` (
    `name`       VARCHAR(64)  NOT NULL COMMENT '目录项名字，1..64 字符，完整精确匹配',
    `ino`        BIGINT       NOT NULL COMMENT '对应的文件节点号',
    `hit_count`  BIGINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '该条目累计命中次数',
    `created_ms` BIGINT       NOT NULL COMMENT '首次写入时间（Unix 毫秒）',
    `updated_ms` BIGINT       NOT NULL COMMENT '最近一次命中/更新时间（Unix 毫秒）',
    PRIMARY KEY (`name`),
    KEY `idx_directory_cache_ino` (`ino`),
    KEY `idx_directory_cache_hits` (`hit_count` DESC)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin
  COMMENT='服务端文件路径目录缓存表（名字->节点号 + 每条命中次数）';
