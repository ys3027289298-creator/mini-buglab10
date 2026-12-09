# mini-buglab10

存储链路组件，缺陷在运行时暴露。

```
make run
```

## segmerge（段合并）

段以半开区间 `[start, start+len)` 表示。基线 `src/segmerge.c` 的
`sg_merge` 只比较 `start` 相等，导致 `[0,100)` 与 `[100,200)` 这种
首尾相接、起点不同的两段不会合并，压测时段数只增不降。

修复后（`include/segmerge.h`、`src/segmerge.c`）：

- 首尾相接（`a.end == b.start`，间隔 0）与重叠（含同起点、包含）都合并；
  存在正间隔的两段不合并；
- 合并结果为 `[min(start), max(end))`，长度 = 两段长度之和 - 重叠长度；
- 任意插入顺序先排序再线性归并，`A-B-C` 传递相接一次收敛；重复调用幂等；
- 段表容量 `SG` 从 8 扩到 16384，覆盖段数 2..10000 逐档；合并后规范段
  紧凑到 `e[0..k)` 且 `used=1`，被吸收行 `used=0`，`sg_count()` 即有效段数；
- 两条段的热路径无循环、无回调，O2 下中位数约 1.7ns/次（门限 30ns）。

八条验收的一键证据（O2 严格时间闸门 + O0 + ASan/UBSan + 全部 21 个测试
二进制回归 + 基线负对照）：

```
make segmerge-accept
# 或
bash scripts/verify_segmerge.sh
```

- 严格正确性与规模套件：`tests/test_segmerge.c`（约 653 万项断言，
  含间隔 0..1MiB 逐整数档、段数 2..10000 逐档、一万轮合并收敛、
  3000 组随机区间对拍独立参考实现）；
- 30ns 微基准与闸门：`tests/test_segmerge_bench.c`（21 轮 × 200 万次中位数）；
- 原始日志与基线负对照：`artifacts/evidence/`；设计与闸门对照见
  `docs/segmerge.md`。
