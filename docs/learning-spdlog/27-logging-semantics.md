# 27：日志语义——过滤、顺序、送达与可审计性

日志库不是“把字符串写进文件”的单一函数。它是一条允许过滤、排队、复制、格式化、分发、失败和丢弃的流水线。只有给每一段写出语义，才能知道一条日志到底意味着什么。

## 27.1 先定义 log event

从概念上，一条日志事件至少包含：

```text
event = {
  occurrence: 业务事件何时发生,
  severity,
  payload / fields,
  source location,
  logger identity,
  execution context,
  event identity(optional)
}
```

spdlog 的 `log_msg` 包含 logger name、level、时间、thread id、source 与 payload 等信息。但业务 correlation id、trace id、user/request identity 需应用自己提供。

“日志打印时间”也可能有多个：业务事件发生时间、调用 logger 时间、worker 格式化时间、sink 写入时间、远端接收时间。不要默认一个 timestamp 能代表全部。

## 27.2 一条消息的决策树

```text
call site
 ├─ compile-time level 删除？── yes → 参数甚至不求值
 └─ no
     ├─ logger level 过滤？──── yes → 无 event 进入 sink
     └─ no
         ├─ sync 直接分发
         └─ async 尝试入 bounded queue
              ├─ accepted
              ├─ block
              ├─ drop oldest
              └─ drop newest

for each sink:
 ├─ sink level 过滤？──────── yes → 此 sink 不接收
 └─ no → format → output → maybe error
```

因此“调用过 `info()`”不推出“所有目标都有一条记录”。

## 27.3 compile-time filtering 与 runtime filtering

两者语义不同：

### Compile-time

宏在预处理/编译阶段消除调用，参数不求值，几乎不产生运行期开销。

### Runtime

调用表达式已经进入程序；库可以在昂贵格式化前根据 level 早退，但调用参数的 C++ 求值规则仍适用。

工程规则：日志参数只读取已经存在的业务值，不承担修改状态、计数或调用必须执行的函数。

## 27.4 logger level 和 sink level 是两级策略

logger level 控制事件是否进入 logger 的分发路径；每个 sink level 再控制自己是否消费。

```text
logger accepts warn
  ├─ console(level=info) accepts
  ├─ file(level=debug) accepts
  └─ alert(level=err) rejects
```

这种组合适合不同输出目标，但也意味着 sinks 的记录集合天然可能不同。故障排查时不能只问“logger level 是多少”，还要看每个 sink。

## 27.5 fan-out 不是事务

logger 按顺序遍历 sinks，每个 sink 独立 filter、format 和 output。若第一个文件 sink 成功、第二个网络 sink 失败，已写入文件的操作不会自动回滚。

```text
sink A commit
sink B fail
result: partial delivery
```

mutex 只能保护各自局部状态，不能创造跨文件/网络的原子提交。要获得跨目标 transaction，需要准备、提交、回滚/恢复日志等协议，成本和失败状态会大幅增加。

对观测日志，partial delivery 往往可接受；对财务/审计事件，不应依赖普通 fan-out 获得事务语义。

## 27.6 sync 模式的精确含义

同步 logger 通常表示：调用线程在返回前完成 logger 的过滤、pattern 格式化以及 sink 调用。

它可以推出：

- 不存在“尚在 async queue 中”的这条消息；
- sink 调用产生的延迟直接计入调用者；
- 借用的临时 payload 可在调用栈内消费。

它不能自动推出：

- 设备持久化；
- 多 sink 原子成功；
- 其他进程不会交错写；
- sink 吞掉/处理错误后的业务操作失败。

## 27.7 async 模式的精确含义

async logger 将拥有数据的消息交给 bounded queue，调用线程与 worker 在 queue 边界解耦。

成功入队可以推出的是：

```text
在进程内存中，queue/thread-pool 协议已经接受这项工作
```

它还不是：

```text
sink 已执行
stdio 已 flush
kernel 已接受
设备已持久化
远端已处理
```

进程突然退出时，未消费 queue 是易失的。若业务要求 crash 后继续投递，需要进程外 durable queue/WAL 等机制。

## 27.8 delivery semantics 要以边界命名

经典术语必须说明“从哪里到哪里”：

- **at-most-once**：不重试或不可恢复丢弃，可能丢但协议不主动重复；
- **at-least-once**：失败不确定时重试，尽力不丢但可能重复；
- **exactly-once effect**：目标业务效果恰好一次，通常需要 identity、持久去重和事务。

一个内存日志库通常不独立提供跨进程 crash、网络分区、远端持久化意义上的 exactly-once。声称可靠前应写：

```text
source boundary → destination boundary
failure model
retry behavior
duplicate behavior
acknowledgment meaning
```

## 27.9 ordering 也要以边界命名

至少存在以下顺序：

```text
program order
logger call order
queue linearization order
worker dequeue order
per-sink lock acquisition order
file byte order
wall-clock timestamp order
remote processing order
```

这些不天然相等：

- 多 producer 没有单一程序顺序；
- 时钟可能调整，时间戳不一定严格递增；
- 多 worker 可让完成顺序变化；
- 多 sink 各有锁，没有共同全序；
- 网络和重试会改变到达/处理顺序。

若顺序是业务条件，给 event 增加明确 sequence number，并定义它由谁分配、作用域是什么、重启后如何延续。

## 27.10 flush 是 barrier，但 barrier 到哪层

逻辑上，flush 常被使用者理解为：此前相关消息先被处理，然后执行 sink flush。对 async 系统，还要看 flush 是入队操作还是调用者直接操作、worker 数量以及前后消息排序规则。

即便队列顺序得到满足，sink flush 的底层常规语义也通常止于 stdio/OS 边界，而非强持久化。

所以接口文档最好写成：

```text
queue ordering guarantee
sink flush invocation guarantee
underlying I/O flush guarantee
crash/power-loss non-guarantee
```

不要只写一个含义模糊的“已刷新”。

## 27.11 error handler 不等于恢复

日志失败时可以调用 error handler、写 stderr 或更新指标。但这些动作只是**报告**；除非协议明确实现重试/切换/持久化，否则它们不会自动恢复原消息。

错误处理还有递归风险：日志系统的 error handler 若再次使用同一日志系统，可能重复失败、重入锁或无限递归。最低依赖的应急通道通常应简单、限频，并避免依赖正在失败的组件。

## 27.12 日志观测不等于审计账本

普通应用日志常优化：

- 低延迟；
- 可过滤；
- 可轮转删除；
- 可在过载时丢弃；
- 文本便于诊断。

审计记录往往要求：

- 关键事件不可被 level 过滤；
- identity、权限、时间来源明确；
- 防篡改/访问控制；
- retention policy；
- crash recovery；
- 完整性和缺口可检测；
- 隐私与法规约束。

因此不要仅靠给普通 logger 换一个文件名就声称满足审计。两者可以共享格式化/传输组件，但必须有不同契约和治理。

## 27.13 日志本身也是敏感数据

日志可能泄露 token、password、cookie、个人信息、路径、SQL 参数和内存内容。设计时应处理：

- 字段 allowlist 与脱敏；
- 文件权限和传输加密；
- retention 与删除；
- 多租户隔离；
- 防止用户输入制造 log injection；
- 防止高基数字段拖垮存储/检索。

“调试方便”不能替代数据最小化原则。日志 API 最好让敏感字段在结构上可识别，而不是寄望开发者每次手工拼字符串时都记得遮盖。

## 27.14 structured logging 的本质

结构化日志不只是 JSON 外观，而是稳定 schema：

```text
timestamp, severity, service, event_name,
request_id, trace_id, actor_id, result, error_code, schema_version
```

自由文本适合人读，稳定字段适合过滤、聚合和演进。好的事件同时包含：

- 稳定机器字段表达“发生了什么”；
- 有限的人类文本补充上下文；
- schema/version 说明兼容方式。

不要把动态值塞进 `event_name`，否则会形成无限类别；也不要把所有信息塞进一个 message，导致机器只能重新解析文本。

## 27.15 backtrace buffer 也不是 durable storage

内存 backtrace 保存最近若干消息，触发时再 dump。这对“错误发生前发生了什么”很有价值，但它仍受进程生命周期和容量约束：

- 尚未 dump 时 crash 可能全部丢失；
- 环形容量会覆盖旧消息；
- dump 仍要经过 sink/I/O；
- 敏感数据在内存中停留时间变长。

它是诊断策略，不是 WAL。

## 27.16 给项目写一份日志契约

可以从这个最小模板开始：

```text
事件分类：diagnostic / security / audit / metric
允许过滤：哪些级别、由谁配置
队列策略：容量、block/drop、告警阈值
顺序范围：per producer / per logger / per destination
flush 边界：stdio / kernel / durable protocol
错误处理：报告、降级、重试、限频
关闭协议：停止 producer、drain timeout、失败处置
隐私：禁止字段、脱敏、权限、retention
验证指标：drop count、queue delay、sink errors、disk usage
```

没有这份契约时，开发者会把各自直觉当作库保证。

## 27.17 一个保证矩阵

| 场景 | 可合理主张 | 不能据此主张 |
|---|---|---|
| compile-time disabled | 被删调用无运行期开销/参数求值 | 副作用仍执行 |
| runtime level rejected | 避免后续格式化与 sink I/O | 调用点参数绝对零成本 |
| sync call returned | sink 调用路径已经返回 | 掉电后数据仍在 |
| async enqueue returned | 进程内 queue 已按策略处理 | sink 已完成 |
| one `_mt` sink | 同一实例内部串行 | 多 sink/多进程事务 |
| `fflush` success | stdio buffer 已提交到底层 | 介质永久保存 |
| TCP send success | 本地内核接受部分/全部字节 | 远端业务处理完成 |

## 27.18 本章检验

1. 为什么“调用 logger”不等于“产生了可保存事件”？
2. multi-sink partial delivery 是怎样形成的？
3. async 入队成功的保证停在哪一层？
4. 为什么 exactly-once 不是选一个 socket 参数就能获得？
5. 观测日志和审计记录最本质的契约差异是什么？
6. 你当前项目的 flush、ordering 和 drop policy 能否各用一句无歧义的话描述？

下一章从这些语义反推结构：[28 架构的本质](28-architecture-boundaries.md)。
