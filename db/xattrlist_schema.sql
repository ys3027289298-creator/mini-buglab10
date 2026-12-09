-- xattrlist 属性表（SQLite 方言，无外部依赖；与仓库里其它链路组件的
-- db/schema.sql 风格一致）。
--
-- 链路对应关系（题面最后一句）：
--   服务端在“文件路径”上用 include/xattrlist.h 的 xlt_t 维护该文件的
--   属性名集合（去重、按名查、列表、删除都在内存里完成，纳秒级）；
--   属性记录落本库 xattr_attrs 表；前端按接口
--   GET /api/files/{path}/xattrs 读取 v_file_xattrs 视图显示属性列表。
--
-- 唯一性约束 UNIQUE(path, name) 从数据库层保证“同一个属性名只有一行”，
-- 与 xl_add 的同名幂等去重互为双保险：即使写入侧重复提交，也不会产生
-- 两条同名属性；删除即 DELETE 行，服务端随后 xl_del 同步内存集合。

CREATE TABLE IF NOT EXISTS xattr_attrs (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    path       TEXT    NOT NULL,                  -- 服务端文件路径
    name       TEXT    NOT NULL,                  -- 属性名，1..64 字节，区分大小写
    created_at TEXT    NOT NULL DEFAULT (datetime('now')),
    updated_at TEXT    NOT NULL DEFAULT (datetime('now')),
    UNIQUE (path, name)
);

CREATE INDEX IF NOT EXISTS idx_xattr_attrs_path
    ON xattr_attrs (path);

-- 每个文件的属性名列表：前端接口直接按 path 查询并按名字排序返回。
CREATE VIEW IF NOT EXISTS v_file_xattrs AS
    SELECT path, name
    FROM xattr_attrs
    ORDER BY path, name;
