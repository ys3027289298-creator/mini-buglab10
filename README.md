# mini-buglab10

存储链路组件，缺陷在运行时暴露。

```
make run            # ASan/UBSan
make MODE=plain run # 无插桩，纳秒级延迟预算在该构建下强制
make MODE=tsan run  # WSL2 内核 6.x 下需 setarch $(uname -m) -R 关 ASLR
```

## 页错误映射（pagefault）

缺页按**页号**映射而不是按原始地址，修复“同一页两个地址各映射一次、
压测一页被映射几百次、物理框用光”的问题。

- `src/pagefault.c`：开址寻址哈希表，页号为键。同页任意地址只占一条映射、
  一个物理框；不同页各占一个。页大小 4K..64M（2 的幂）可配，映射页数硬卡在
  物理框数内，框满返回 `PF_FULL`。负地址按向负无穷取整归页。
- `src/pfdb.c`：映射表落数据库的页表，后端接口注入；新映射才落库，
  重启可用 `pfdb_load` 按 (页号,框号) 记录还原。
- `src/pflog.c`：映射日志进对象存储，后端接口注入；只有真正新建的映射
  （及回收）产生日志对象，重复缺页不刷重复日志。
- `src/procview.c`：前端按进程查询映射了多少页 / 用了多少框。

### 验收条件与对应测试

| 条件 | 测试 |
| --- | --- |
| 同一页地址只映射一次；映射后页内任意地址可读 | `test_pagefault` |
| 不同页各映射一次；映射页数不超过物理框数 | `test_pf_frames` |
| 一万页没有一页被映射两次（每页再缺页 3 次） | `test_pf_10k` |
| 映射一次 ≤ 50ns | `test_pf_latency`（plain/-O2 实测约 16–24ns） |
| 页大小 4M→64M 每档满足前四条 | `test_pf_gears` |
| 地址页首→页尾每档满足前三条 | `test_pf_addrs` |
| 释放/重映射回填正确、负地址归页 | `test_pf_churn` |
| 映射表落库/还原、日志去重、前端按进程计数 | `test_pfdb` `test_pflog` `test_procview` |
