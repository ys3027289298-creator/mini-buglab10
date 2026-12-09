# mini-buglab10 · fiemap 区间映射（接缝归属修复 + 读路径/数据库/前端闭环）

存储链路组件 `fiemap`：文件逻辑字节偏移 → 所属区间 → 物理块号。
本仓库保留全部 20 个链路组件及其原始演示测试；本次修复并扩展的是
**文件区间映射 `fiemap`** 这一条链路，其余 19 个组件的既有缺陷不在
本次范围内。

```bash
make run                 # 默认 ASan+UBSan(-O0)：构建并运行全部 28 个测试，打印每个退出码
make MODE=plain accept   # -O2 无插桩：逐个运行全部测试，任一失败即 make 失败；30ns 延迟闸门在此构建强制
make fmserver            # 构建并启动服务端参考进程（HTTP API + 前端页面，默认 :18080）
make sqlite-demo         # 真实 SQLite 区间表建表/写入/重启还原验证（链接 -lsqlite3）
```

> 纳秒级预算只在非插桩构建强制：ASan/UBSan/TSan 会把每次访存放大
> 数倍，`test_fm_latency` 在插桩构建下只报告计时、不判失败（与
> `test_pf_latency` 等本仓库其它验收测试同一约定）。

---

## 1. 缺陷与根因

报告现象：偏移正好落在两个相邻区间的接缝上时，查询归了前一个区间；
而接缝那个字节按存储约定属于后一个区间。压测里接缝批次读到的物理块
全是前一段的，从物理块读出的内容与偏移上写入的不一致。

原始实现（`src/fiemap.c`）：

```c
int fm_lookup(const fmt_t *t, long off) {
    /* 区间判成闭区间，落在边界上时返回前一个区间的物理块 */
    for (int i = 0; i < t->n; i++)
        if (t->e[i].used && off >= t->e[i].start &&
            off <= t->e[i].start + t->e[i].len) return t->e[i].phys;
    return -1;
}
```

对报告样例 `A=[0,100)→块10`、`B=[100,200)→块20`：接缝 `off=100`
同时满足 A 的闭区间右端 `off <= 100`，而扫描按添加顺序先命中 A，
于是返回 **10**（修复前基线实测：`fiemap: off=100 -> 10 (expect 20)`）。

**修复后的契约是半开区间 `[start, start+len)`**：

- 区间只覆盖 `start .. start+len-1`；
- 接缝 `off == 后一段.start == 前一段.start+len` 归**后一段**；
- 区间外（文件头之前、空洞、整表尾之后、负偏移）返回 `-1`（找不到）；
- 查询是纯函数，同一偏移任意次结果相同。

实现上 `fm_build` 后区间按 `start` 升序，`fm_lookup64` 用
**无分支 upper_bound** 取“最后一个 `start <= off` 的区间”——接缝处
选中的自然是后一段——再用 `off - start < len` 做半开包含判定
（减法而非 `start+len`，避免长偏移溢出）。未 `fm_build` 的调用走
同样半开判定的顺序回退，旧的 `fm_init/fm_add/fm_lookup` 用法与
`tests/test_fiemap.c` 演示场景保持兼容。容量从旧的固定 `FM=16`
改为动态增长，上限只受内存约束，验收到 **10,000,000 段**。

---

## 2. 交付的链路分层（对应任务最后一段的架构要求）

| 层 | 文件 | 职责 |
| --- | --- | --- |
| 区间映射核心 | `include/fiemap.h` `src/fiemap.c` | 半开区间、接缝归后段、动态数组、排序建索引、无分支二分 O(log n)、旧 API 兼容 |
| 服务端读路径 | `include/fmstore.h` `src/fmstore.c` | 物理介质卷 `fmvolume_t`；偏移→区间→`phys*blk_size+(off-start)` 物理寻址；`fm_read_byte/write_byte` 与跨接缝自动拆分的 `fm_read_at/fm_write_at`；空洞/越界报错 |
| 数据库区间表 | `include/fmdb.h` `src/fmdb.c` `tests/fm_memdb.h` | `fmdb_t` 把 `(file_id,seq,start,len,phys)` 行写入数据库“区间表”；后端接口 `put/count/get_at` 注入，核心不绑定驱动；`fmdb_load` 重启还原 |
| 真实数据库验证 | `tools/fm_sqlite_demo.c` | SQLite 表 `fm_interval`（主键 `(file_id,seq)`）建表→写 5 行→重开库→`fmdb_load`→接缝查询，`make sqlite-demo` 实跑通过 |
| 前端接口 | `include/fmapi.h` `src/fmapi.c` | 与传输无关的 JSON API 与路由：`GET /api/files`（每个文件占多少区间）、`GET /api/files/<id>/intervals`（区间表）、`GET /api/files/<id>/read?offset=N`（走读路径返回归属区间/物理块/内容 hex） |
| HTTP 服务 | `include/fmhttp.h` `src/fmhttp.c` | 最小 HTTP/1.1 服务器（POSIX socket、acceptor 线程、`Connection: close`、临时端口），并托管前端静态页 |
| 服务进程 | `tools/fmserver.c` | 参考服务：4 个演示文件（64 接缝段 / 报告两区间 / 1MiB 单段 / 含空洞），`make fmserver` 后 `./build/fmserver [--port 18080] [--web-root web]` |
| 前端页面 | `web/index.html` | 纯原生 HTML/JS/CSS（无外部依赖）：文件表显示每个文件的区间数；点开看区间表（接缝起点高亮）；输入偏移走读接口，展示归属区间、是否接缝起点、物理块与内容 hex，区间外显示“找不到” |

---

## 3. 验收条件与对应测试（八条全部有自动化断言）

所有测试用 `tests/check.h` 的 `CHECK` 宏累加失败数，`main` 返回失败
数，Makefile/CI 可靠退出码判断。

| # | 验收条件 | 测试 | 实测结果 |
| --- | --- | --- | --- |
| 1 | 接缝偏移归后一个区间 | `test_fiemap`、`test_fm_seam`、`test_fm_random`（125,088 个强制接缝）、`test_fm_scales`（每档接缝）、`test_fm_lengths`（22 长度档接缝）、`test_fm_store`（1999 条接缝批）、`test_fmdb`、`test_fmapi`（HTTP） | 全部 PASS；修复前 `off=100→10`，修复后 `→20` |
| 2 | 区间中间归自己 | 同上各测试的首/中/尾字节断言 | 全部 PASS |
| 3 | 区间之外返回找不到 | `test_fm_seam`（负偏移/表尾/远超范围）、`test_fm_lengths`（表外+空洞）、`test_fm_store`（空洞范围读 -1）、`test_fmdb`、`test_fmapi`（HTTP 404） | 全部返回 `-1` / HTTP 404 |
| 4 | 同一偏移查两次结果相同 | `test_fiemap`（32 次重复）、`test_fm_seam`（`check_repeat` 三次）、`test_fm_scales`（每个检查点双查）、`test_fm_random`（每 1000 次抽查） | 全部一致 |
| 5 | 查一次 ≤ 30 ns | `test_fm_latency`（plain/-O2 硬闸门，ASan 下 report-only） | N=16 热表 11 轮×1048576 次/轮：**best 17.04 ns、median 18.27 ns**（共享 16 核机器多轮 best 区间 15.4–23.6 ns，闸门 best≤30 稳定通过） |
| 6 | 100 万随机偏移零归错 | `test_fm_random` | **1,000,000 个随机偏移（含 125,088 强制接缝）对独立预言机零误判**；另对 50 段 482 字节小表逐字节穷尽核对 `bad=0` |
| 7 | 区间数 1→10,000,000 每档满足前四条 | `test_fm_scales` | 20 档 `{1,2,3,4,5,8,16,…,65536,262144,1048576,4194304,10000000}` 全部 PASS；plain/-O2 下 1000 万档构建+检查约 **174 ms**（ASan/-O0 插桩下约 17.6 s） |
| 8 | 区间长度 1 B→1 MiB 每档满足前三条 | `test_fm_lengths` | 22 档 `{1,2,3,4,7,8,…,262144,1048576}` 全部 PASS；并区分“相邻接缝”与“同长度留空洞” |

端到端事故复现与修复证据（`test_fm_store`）：

- 2000 个相邻 37 字节区间、每段独立物理块与可辨识内容模式；
- 修复后读路径在 **1999 条接缝上内容不一致数 = 0**；
- 用旧闭区间选择逻辑对照：**1999/1999 条接缝都选到前一段物理块**，
  且前一段内容与接缝应写入字节 **1999/1999 不一致**——与报告现象
  逐条吻合，证明根因判断与修复方向正确；
- `[50,200)` 跨接缝范围读与写入梯度逐字节一致；接缝 `off=100`
  读到后段字节 `0x64`。

数据库与接口实测（本机实跑输出）：

```text
$ make sqlite-demo
sqlite: table fm_interval ready at build/fm_interval.db
sqlite: SELECT COUNT(*) FROM fm_interval = 5
sqlite: reload + seam lookups: off=100 -> 20 (expect 20)
SQLITE-DEMO: PASS —— 区间表真实落库 build/fm_interval.db，重启还原，接缝语义正确

$ ./build/fmserver --port 18080 &
$ curl -s http://127.0.0.1:18080/api/files
{"ok":true,"files":[{"file_id":101,"interval_count":64},{"file_id":102,"interval_count":2},
                    {"file_id":103,"interval_count":1},{"file_id":104,"interval_count":2}]}
$ curl -s "http://127.0.0.1:18080/api/files/102/read?offset=100"
{"ok":true,...,"offset":100,"found":true,"at_interval_start":true,
 "interval":{"start":100,"len":100,"phys":20},
 "content":{"chunk_len":32,"byte":100,"hex":"6465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f80818283"}}}
$ curl -s -w '%{http_code}' "http://127.0.0.1:18080/api/files/104/read?offset=96"
{"ok":false,"error":"not_found",...}HTTP 404
$ curl -s -o /dev/null -w '%{http_code} %{size_download}B\n' http://127.0.0.1:18080/
200 8358B
```

---

## 4. 测试文件清单（`make run` 自动构建运行）

| 测试 | 覆盖 |
| --- | --- |
| `tests/test_fiemap.c` | 原始演示用例 + 硬断言回归（接缝 100→20、旧调用方式回退、`fm_find`） |
| `tests/test_fm_seam.c` | 条件 1–4；旧闭区间实现对照复现；不等长链；乱序添加走 qsort |
| `tests/test_fm_random.c` | 条件 6（100 万随机 + 独立预言机）与小表逐字节穷尽 |
| `tests/test_fm_scales.c` | 条件 7（区间数 1..1000 万 20 档） |
| `tests/test_fm_lengths.c` | 条件 8（长度 1B..1MiB 22 档 + 空洞区分） |
| `tests/test_fm_latency.c` | 条件 5（30ns 闸门，plain/-O2 强制，插桩 report-only；附规模曲线） |
| `tests/test_fm_store.c` | 读路径端到端内容一致性 + 旧缺陷对照 + 跨接缝范围读 |
| `tests/test_fmdb.c` | 区间表落库/重启装载/逐行核对/非法后端 |
| `tests/test_fmapi.c` | JSON 接口、路由状态码、真实 HTTP 回环端到端（临时端口） |

辅助：`tests/check.h`（断言宏）、`tests/fm_memdb.h`（内存数据库后端）。

## 5. 设计说明与边界

- **为什么 30ns 闸门只在 N=16 热表上硬判**：30ns 是单次映射的
  延迟预算，对应服务端读路径的常驻热表（原组件 `FM=16` 的固定表
  量级、索引驻留 L1）。二分在千万段随机查询下受内存/缓存延迟支配
  （plain/-O2 实测 N=1M best≈0.2µs），不可能也不应该用同一阈值
  要求；任务对规模档的要求明确只落在前四条正确性性质上（条件 7、8
  的措辞）。`test_fm_latency` 如实打印 N=16/256/1K/16K/1M 曲线，
  不掩盖大表代价。
- **确定性**：`fm_lookup64` 只读、无随机、无缓存写入；`fm_build`
  是唯一的排序步骤，建索引后查询路径无副作用。
- **物理寻址约定**：区间 `phys` 为起始物理块号，区间内字节寻址
  `phys*blk_size + (off-start)`；`fm_phys_addr` 校验块号与区间
  范围，杜绝越界。演示与测试让每段小于块长或配足卷容量。
- **并发**：核心映射本身可被多线程只读共享；HTTP 参考服务器采用
  单 acceptor 线程 + 连接内串行处理（演示用途），测试以回环请求
  验证；Makefile 仍保留 `MODE=tsan` 可做线程消毒构建。
- 环境：gcc 13.3（Ubuntu 24.04）、`-std=c11`、WSL2（Linux 6.18，
  AMD Ryzen 7 9700X，16 线程），计时为共享主机上与其它并行作业
  同机测得；性能数字取多轮最好批均。
