# mini-buglab10

存储链路组件，缺陷在运行时暴露。

```
make run
```

## dentcache 目录缓存（本次修复）

32 字符名字查不到的根因是 `strncpy(name, 31)` 截断 + `char name[32]`
无终止符 + 16 槽容量。已改为 1..64 字节完整键、32768 槽开放寻址哈希、
长度+完整字节精确比较、同名幂等；实测加 ≈20–29 ns、查 ≈20–24 ns
（预算 40/35 ns），10744 项契约断言全过。

一键验收（ASan/UBSan 契约 + -O2 契约 + 性能基准 + 服务端/数据库/前端 e2e）：

```
bash acceptance/run_acceptance.sh
```

详见 `acceptance/README.md`；产品链路（C HTTP 服务 + SQLite 目录缓存表 +
命中次数前端）见 `server/`、`db/`、`web/`。
