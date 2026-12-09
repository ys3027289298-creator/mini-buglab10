# mini-buglab10

存储链路组件，缺陷在运行时暴露。

```
make run
```

`make run` 会构建并运行 `tests/test_*.c` 下全部 20 个组件测试；
任一测试以非零码退出时，`make run` 整体失败（不再只打印 `exit=`）。

## refwalk 引用可达性（已修复）

`src/refwalk.c` 原实现只查一跳，`1 -> 2 -> 3` 这类两跳路径判为不可达，
导致 GC 误收仍被引用的对象。现已改为动态引用表 + 前向星邻接 +
位图 visited 的迭代 DFS，支持任意跳数、环、自引用与百万对象规模，
并新增 `rw_path`（路径还原）、`rw_out_links`（前端引用关系接口）、
`rw_destroy` 等接口。

八条验收判据（一跳 / 多跳 / 无路径不报 / 自引用 / 单次 ≤200µs /
1 万随机图零漏查 / 对象数 8→1,000,000 各档 / 路径长度 1→999999 各档）
固化在 `tests/test_refwalk.c`，运行：

```
make run                         # 默认 ASan+UBSan，含 refwalk 验收套件
make MODE=release run            # -O2 无消毒器全量回归
make bench-refwalk               # refwalk 单独的 -O2 时延基准（wall+CPU）
```

实测证据与判据对照见 `artifacts/refwalk_fix_report.md`，
原始日志在 `artifacts/make_run_asan_final.log`、
`artifacts/make_run_release.log`、`artifacts/refwalk_bench_final.log`。
