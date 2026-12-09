-- 写盘队列的数据库队列表（SQLite，无外部依赖）。
-- 每条被接收的写先落 wq_writes（队列记录，landed=0 表示仍在队列中）；
-- wq_merge 只合并首尾严格相邻的区间，合并后的存活组落 wq_landed，
-- 并把对应的原始写标记 landed=1、回填 group_id。
-- wq_queue_state 是每个队列的深度/累计计数，前端 GET /api/queues 读它和内存深度。

CREATE TABLE IF NOT EXISTS wq_writes (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    queue       TEXT    NOT NULL,
    seq         INTEGER NOT NULL,              -- 队列内单调写序号
    sec         INTEGER NOT NULL,              -- 起始扇区号（0..1,000,000+）
    len         INTEGER NOT NULL,              -- 写长度（扇区数）
    tag         INTEGER NOT NULL DEFAULT 0,    -- 调用方内容标记（压测中与 seq 一致）
    batch       INTEGER NOT NULL DEFAULT 0,    -- 所属合并批次
    landed      INTEGER NOT NULL DEFAULT 0,    -- 0=在队列中 1=已合并落盘
    group_id    INTEGER,                       -- 对应 wq_landed.id
    created_at  TEXT    NOT NULL DEFAULT (datetime('now')),
    UNIQUE(queue, seq)
);

CREATE INDEX IF NOT EXISTS idx_wq_writes_queue_landed
    ON wq_writes(queue, landed);

CREATE TABLE IF NOT EXISTS wq_landed (
    id             INTEGER PRIMARY KEY AUTOINCREMENT,
    queue          TEXT    NOT NULL,
    group_seq      INTEGER NOT NULL,           -- 该组合并后首条写的 seq
    sec            INTEGER NOT NULL,           -- 合并后起始扇区
    len            INTEGER NOT NULL,           -- 合并后总长度（= 各原始写长度之和）
    writes_merged  INTEGER NOT NULL,           -- 组内原始写条数（同扇区写各成一组时为 1）
    merge_actions  INTEGER NOT NULL,           -- 形成该组发生的合并动作数（= writes_merged-1）
    object_key     TEXT    NOT NULL UNIQUE,    -- 对象存储中的 key
    created_at     TEXT    NOT NULL DEFAULT (datetime('now')),
    UNIQUE(queue, group_seq)
);

CREATE TABLE IF NOT EXISTS wq_queue_state (
    queue         TEXT PRIMARY KEY,
    pending       INTEGER NOT NULL DEFAULT 0,  -- 内存队列当前深度（上次 flush 后为 0）
    total_writes  INTEGER NOT NULL DEFAULT 0,  -- 累计接收写条数
    total_landed  INTEGER NOT NULL DEFAULT 0,  -- 累计落盘的原始写条数
    total_groups  INTEGER NOT NULL DEFAULT 0,  -- 累计落盘合并组数
    total_merges  INTEGER NOT NULL DEFAULT 0,  -- 累计合并动作数（只含真正相邻）
    updated_at    TEXT    NOT NULL DEFAULT (datetime('now'))
);
