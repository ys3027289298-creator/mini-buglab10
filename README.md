# mini-buglab10

存储链路组件，缺陷在运行时暴露。

```
make run
```

## xattrlist 属性列表（本次修复）

`include/xattrlist.h` + `src/xattrlist.c` 修复“同名属性在列表里出现两条、
按名字查只有一条、已删属性仍列出”的缺陷：加入即按名去重，列表走紧凑存活
清单，新增按名查询（`xl_find/xl_lookup/xl_get`）与删除（`xl_del`）接口，
容量扩到 16384、名字支持 1..64 字符。题面八项指标（含列一次 ≤ 60ns、
1..10000 数量逐档、1..64 长度逐档）由专项验收覆盖：

```
make xattr-accept          # -O2 全量验收 + 60ns 严格闸门
make xattr-accept-asan     # ASan+UBSan 验收
bash scripts/verify_xattrlist.sh   # 全模式证据 -> artifacts/evidence/
```

详见 `docs/xattrlist.md` 与 `db/xattrlist_schema.sql`（属性表落库与前端
接口链路）。
