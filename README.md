# mini-buglab10

存储链路组件，缺陷在运行时暴露。

```
make run
```

## wqueue：同扇区写被错误合并的修复

`src/wqueue.c` 的旧 `wq_merge` 用 `sec` 相等判定相邻，把同一个扇区的两次写
当成重复项，直接把后一条标记删除——同扇区连写两次只剩一次、读回旧内容；
压测同扇区写十次最后只落盘一次。

修复后的合并规则（`include/wqueue.h`、`src/wqueue.c`）：

- 同一个扇区起点的多次写是独立记录，**绝不合并**，两条都保留；
- 只有区间首尾严格相接（`a.sec + a.len == b.sec`）的写才合并，
  乱序先按 `sec` 稳定排序再线性归并；
- 合并后长度相加，写的总量不变；`wq_merge` 返回值只统计真正的合并动作；
- 条目带 `seq`/`parts` 溯源字段，`parts` 记录每组包含的原始写条数；
- 队列容量 `WQ` 默认 16，可用 `-DWQ=<档位>` 重编同一套代码。

## 验收

```
make accept            # 等价于 bash acceptance/run_acceptance.sh
```

验收脚本逐条核对题面八项要求，并跑通服务端写入路径的完整链路，
日志与 JSON 报告在 `artifacts/reports/`，数据库与对象存储证据在
`artifacts/wq/`：

- `tests/test_wqueue.c`：CRIT1–CRIT8 断言套件（58 项检查，ASan/UBSan 下通过）；
- 容量档位 16…4096（17 个档位）逐档 `-O2 -DWQ=` 重编运行，
  40ns/次合并硬门槛在 `-O2` 档位二进制上断言（实测约 2–3ns）；
- 扇区号 0…1,000,000 逐值扫描同扇区不合并与相邻合并；
- 新套件对基线 `ab442ac` 代码红/绿对照（`artifacts/reports/red_baseline.log`）；
- `pipeline/`：写入路径引擎，队列记录落 SQLite `wq_writes`/`wq_landed`/
  `wq_queue_state` 表（`db/schema.sql`），落盘组写对象存储
  （`objstore/`，本地 bucket/key 后端，带逐块负载读回）；
- `server/wq_serve.c`：127.0.0.1 HTTP 服务，`GET /api/queues` 返回每个队列深度，
  `POST /api/write`、`POST /api/flush` 走同一套队列合并与持久化；
- `server/index.html`：前端监控页，轮询接口显示每个队列深度并可发起写入；
- `acceptance/http_e2e.py`：HTTP + 数据库 + 对象存储端到端断言。

其余 19 个组件保持原样，`make run` 仍逐个构建运行全部 `tests/test_*.c`。
