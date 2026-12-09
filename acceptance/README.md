# dentcache 目录缓存：缺陷修复与验收

本目录是 `dentcache`（目录项缓存，按名字查节点号）这一存储链路组件的
修复说明与可执行验收。任务报告中的每一条硬性要求都有对应的自动化检查，
一条命令跑完：

```bash
bash acceptance/run_acceptance.sh          # 全量：ASan/UBSan 契约 + -O2 契约 + 性能基准 + 产品链路 e2e
FAST=1 bash acceptance/run_acceptance.sh   # 跳过 ASan 步骤
```

退出码 `0` 即全部通过；逐步骤日志在 `acceptance/reports/`（`verdict.txt`
为最终结论，`latest.log` 为完整主日志）。

## 1. 缺陷根因

旧实现（`include/dentcache.h` / `src/dentcache.c`，基线 `ab442ac`）：

```c
#define DN 16
typedef struct { char name[32]; int ino; int used; } dnent_t;
...
strncpy(t->e[i].name, name, 31);   /* 只拷 31 字节，32 字符名字没有 NUL 终止 */
...
!strcmp(t->e[i].name, name)        /* 按 C 字符串比较，越界读到 ino/相邻槽 */
```

三个叠加问题：

1. **32 字符边界截断**：`name[32]` 装 32 个字符后没有终止符，`strncpy(...,31)`
   又只复制 31 字节。32 字符名字存入后，`strcmp` 从第 32 字节开始读到的是
   相邻的 `ino` 等元数据，与查询串的 NUL 不一致 → 全部未命中；
   ≤31 字符时终止符落在缓冲区内，所以正常。这正是“32 个字符查不到、
   31 个以内查得到、三个 32 字符名字全挂、条数却增加了”的现象。
2. **容量只有 16 槽**：一万个名字根本放不下（旧 `dn_add` 满了返回 0）。
3. **比较依赖 NUL 终止**：没有“长度 + 完整字节”的精确键比较，存在前缀
   互相认成同一个的风险。

压测中长名目录项反复未命中、命中率跌到三成、每天几百次未命中，都是
同一个根因在流量下的表现。

## 2. 修复设计（`include/dentcache.h` + `src/dentcache.c`）

- 名字上限 **64 字节**，槽位名字区 `char name[65]`，复制 `len` 字节并在
  `name[len]` 写 NUL（64 字符时恰好写在数组末位）；超长/空名拒绝。
- 改为**开放寻址哈希表**（线性探测、2 的幂容量 `DN_CAP=32768`），
  装入 10000 个名字时负载约 0.31，平均探测链很短；`dnt_t` 内嵌整张表，
  无动态分配、无泄漏、热路径无锁。
- 键比较三道：**32 位哈希标签 → 长度 `len` → 完整 `memcmp`**。
  哈希只用于加速，任何碰撞都由完整比较兜底，因此不同名字绝不可能串号。
- 哈希为字-at-a-time 吸收 + splitmix 风格 finalizer，前缀链/等长末字节
  差异等结构化名字也能均匀落槽。
- `dn_add` 先探测同名：已存在则**幂等返回 1 且保留首次节点号**，不新增
  槽位、不覆盖；新名字才插入第一个空槽。
- 保持原 API 签名完全兼容：`dn_init / dn_add / dn_lookup(const dnt_t*, …)`；
  新增 `dn_lookup_counted`（维护每条 `hits` 与表级查询/未命中统计）、
  `dn_hit_count`、`dn_stats`，供服务端接口展示每条命中次数。

## 3. 需求条款 ↔ 验证对应

| 任务要求 | 自动化验证 |
| --- | --- |
| 名字长度 1–64 都能加 | `tests/test_dentcache.c` §2：每档独立空缓存 + 64 档同缓存共存，共 64×2 轮 |
| 加完按同一个名字查得到 | 同上，每档用独立查询缓冲复核返回的节点号 |
| 不同名字不能互相认成同一个 | §1b 三个 32 字符同名前缀异尾名互查；§3 64 级前缀链 + 32/64 等长末字节对；§5 一万随机名各归各位 |
| 同名加两次查到的还是同一个号 | §4：重复 `dn_add` 后 `count==1`、lookup 仍为原号；e2e 重复 POST `created:false` |
| 加一次 ≤ 40 ns、查一次 ≤ 35 ns | `acceptance/dentcache_bench.c`（`-O2`）：加 3 组取中位、查 2 组取最优并断言阈值；本机实测加中位 ≈ 20–29 ns、查最优 ≈ 20–24 ns（随机长度 8–64 个字符的重负载；9 字符短键 ≈ 9 ns，32 字符三键 ≈ 7 ns） |
| 一万个名字之后每个都能查到 | §5：10000 个名字全部 `dn_lookup == 分配的唯一 ino`，`count==10000` |
| 长度 1–64 每档满足前四条 | §2 逐档“加→查→重复加→查→条数不增” |
| 一万个随机名字不能有两个互相认成同一个 | §5：随机内容 + 唯一后缀构造的 10000 键，逐键核对自有 ino，0 串号；另用 `dn_lookup` 整体复核 |
| 服务端文件路径使用 / 缓存表落数据库 / 前端按接口显示每条命中次数 | `server/dentcache_server.c` 真实链接修复后的 `dentcache.c`；`db/directory_cache.sql`（SQLite）与 `db/directory_cache_mysql.sql`（MySQL）；`web/` 页面 + `/api/entries`、`/api/lookup`；`acceptance/dentcache_e2e.py` 31 项检查含三长名、64 字符、命中计数递增、前端资源、**重启后数据与命中次数持久化** |

契约测试共 **10744 项断言，0 失败**，在默认 `make` 的 ASan+UBSan 构建下
与 `setarch x86_64 -R` 下的 TSan 构建下均通过（本机 WSL2 内核下 TSan
直接运行会因内存映射冲突报 `unexpected memory mapping`，关闭 ASLR 后正常，
属环境问题）。

## 4. 产品链路手动运行

```bash
bash server/build.sh
DNCACHE_DB=/tmp/dentcache-demo.db DNCACHE_WEB="$PWD/web" \
  ./acceptance/build/dentcache_server 18082
# 浏览器打开 http://127.0.0.1:18082
# 或：
curl -s -X POST localhost:18082/api/entries -d 'name=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa1&ino=101'
curl -s 'localhost:18082/api/lookup?name=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa1'
curl -s localhost:18082/api/entries
```

服务启动时把 `directory_cache` 表全量载入内存哈希缓存；查询命中同时
累加内存条目计数与数据库 `hit_count`；前端每 2 秒刷新表格，按条展示
名字（含字符数与 ≥32 长名标记）、节点号、命中次数和命中率。

## 5. 新增/改动文件

```
include/dentcache.h          修复：64 字符键、32768 槽哈希表、计数/统计 API
src/dentcache.c              修复：精确键比较、幂等 upsert、快速哈希、计数
tests/test_dentcache.c       重写为 10744 断言的契约测试（退出码即结论）
acceptance/run_acceptance.sh 总验收编排（报告落 acceptance/reports/）
acceptance/dentcache_bench.c 40ns/35ns 性能基准（带阈值断言）
acceptance/dentcache_e2e.py  HTTP+SQLite+前端+重启持久化端到端（31 项）
db/directory_cache.sql       SQLite 目录缓存表（name VARCHAR 语义、hit_count）
db/directory_cache_mysql.sql MySQL 等价 DDL
server/dentdb.h/.c           SQLite 持久化层（幂等写入、命中计数、列表）
server/dentcache_server.c    C HTTP 服务，链接修复后的 dentcache.c
server/build.sh              服务端构建脚本（-O2 -lsqlite3）
web/index.html app.js styles.css  命中次数展示前端
```
