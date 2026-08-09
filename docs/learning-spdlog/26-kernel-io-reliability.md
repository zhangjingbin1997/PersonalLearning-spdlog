# 26：内核 I/O 与可靠性——flush、fsync 和 TCP 分别保证什么

“日志已经写了”可能表示七种不同状态：完成格式化、进入队列、进入 stdio buffer、交给内核、进入 page cache、设备确认、远端应用处理。可靠性讨论必须指出跨过了哪条边界。

## 26.1 从函数调用到设备的路径

文件日志的简化路径：

```text
business thread / async worker
        │
        ▼
spdlog formatter buffer
        │ fwrite
        ▼
C stdio FILE buffer
        │ fflush / buffer full
        ▼
kernel write syscall boundary
        │
        ▼
kernel page cache
        │ writeback
        ▼
filesystem / block layer / device cache
        │
        ▼
persistent media
```

每个箭头都有可能等待、失败或只承诺到下一层。函数返回成功不是“未来所有故障下都不会丢”。

## 26.2 文件描述符不是文件本身

在 Unix 模型中，进程里的 fd 是一个小整数索引；它引用内核中的打开文件状态，后者再关联 inode/vnode 等文件系统对象。

这能解释：

- `dup` 后两个 fd 可共享文件 offset；
- fork 后父子进程可能引用同一个 open file description；
- rename 改的是目录项关系，已打开 fd 仍可能指向原对象；
- close 一个 fd 不等于删除文件内容。

C 的 `FILE*` 又在 fd 上加了一层用户态缓冲和状态。因此 `fwrite` 成功常常只代表数据进入 stdio 管理的路径。

## 26.3 为什么要有用户态缓冲和 page cache

系统调用和设备 I/O 比普通函数/内存访问昂贵。缓冲能把很多小日志合成较少的大写入：

```text
N × tiny writes  →  fewer batched writes
```

收益是吞吐与更少 syscall；代价是：

- 数据在易失层停留更久；
- 错误可能延迟到 flush 才出现；
- crash 时丢失窗口扩大；
- latency 出现批量尖峰。

这又是一个不可能三角：低调用成本、极低持久化延迟、高吞吐不能免费同时获得。

## 26.4 `flush` 的准确边界

spdlog 普通 file sink 的 `flush_()` 最终使用 `file_helper::flush()`，其核心是 C stdio 的 `fflush`。

可以把它理解为：要求 stdio 把用户态缓冲的数据提交给底层流/内核接口，并报告当下可检测的错误。对普通文件，成功后数据通常已进入内核管理范围。

它**不自动等价于**：

- 数据已经到非易失介质；
- 目录项已经持久化；
- 掉电后必然可恢复；
- 多个文件的更新成为原子事务。

spdlog 的 `file_helper` 另有 `sync()` 路径可调用平台的 `fsync`/对应能力，但普通 sink 的常规 `flush()` 不等同于调用这个更强操作。应以当前版本与目标平台源码为准。

## 26.5 `fsync` 也不是一句“绝对落盘”

`fsync(fd)` 旨在请求把该文件相关的已修改数据和必要元数据同步到稳定存储，并等待完成。但实际保证仍与以下因素相关：

- 文件系统实现和挂载选项；
- 设备是否正确实现 flush/barrier；
- 硬件写缓存是否有掉电保护；
- 错误如何传播；
- 目标平台是否拥有相同语义。

所以工程表达应是“在给定 OS、文件系统和设备契约下，调用 fsync 将保证提升到 X”，而不是无限定地说“永不丢”。

## 26.6 创建与 rename 为什么还涉及目录

文件名属于目录项。即使新文件内容已同步，创建、rename、unlink 这类命名变化能否在 crash 后保留，还涉及父目录元数据。

严格的持久化协议经常形如：

```text
write temp
fsync(temp)
rename(temp, target)
fsync(parent directory)
```

具体步骤和保证需以平台/文件系统文档为准。这里的核心不是背模板，而是看到两种不同状态：

```text
file contents state
directory namespace state
```

## 26.7 rotation 是多步状态机，不是事务

spdlog rotating sink 大致维护 cached current size。预计超过阈值时，它会 flush/检查实际大小，随后关闭文件、按编号倒序 rename、重新打开活动文件并更新 size。

可抽象为：

```text
Open(active, size=n)
  → Close
  → Rename old generations high-to-low
  → Rename active to .1
  → Open new active
  → Open(active, size=0)
```

这些是多个系统调用，不存在自动的跨文件事务。进程可能在任意步骤 crash，rename 也可能因权限、跨设备、文件占用或目录状态失败。

因此 rotation 的合理语义是“按策略管理有限数量文件”，不能升级解释为“任何故障点下历史集合始终完整且原子切换”。若日志是审计凭证，需要更强的日志存储协议。

## 26.8 cached size 是性能换不确定性

每条日志都 `stat` 文件会增加系统调用；维护内存中的 current size 更快。但缓存可能与外界变化不一致：

- 另一个进程修改或截断文件；
- 运维工具移动文件；
- 前一次写入只部分成功；
- 文件系统报告延迟错误。

spdlog 在达到 rotation 边界附近进行实际检查，体现常见策略：热路径用便宜近似，临界决策前再获取较强事实。

这个模型可迁移到缓存、限流和 metrics：

> cache 不是事实本身；必须说明失真来源、重新验证时机和错误决策成本。

## 26.9 write 可能短写、被中断或延迟报错

系统 I/O 的稳健循环通常必须考虑：

- 返回的字节数小于请求字节数；
- 被 signal 打断（某些接口/条件下为 `EINTR`）；
- `ENOSPC`、quota、permission、read-only filesystem；
- 错误在 buffer flush/close 时才被发现；
- 网络端关闭产生 `EPIPE` 等错误。

不要凭接口名猜处理细节，应追踪当前封装最终调用什么 API、它怎样循环、错误怎样被翻译。库封装能替你处理机制，但错误契约仍属于架构设计。

## 26.10 阻塞 I/O 在等什么

“阻塞”不是线程停止存在，而是该线程暂时无法继续，OS 可调度其他线程。它可能等待：

- pipe/socket buffer 有空间；
- page fault 读入页面；
- 文件系统锁或设备请求；
- DNS、网络响应或远端窗口；
- terminal/特殊设备。

把 I/O 移到 async worker，只是把等待从业务线程移动到 worker。若 μ 长期小于 λ，queue 最终仍满，系统必须 block 或 drop。

## 26.11 TCP `send` 成功到了哪里

简化路径：

```text
application bytes
  → local socket send buffer
  → TCP segments
  → peer TCP receive buffer
  → peer application read
  → peer application validate/process
  → peer durable storage
```

本地 `send` 成功通常只说明内核接受了一定数量的字节，不说明远端应用已处理。TCP ACK 主要确认传输层字节已到达对端协议栈，不等于业务成功或远端持久化。

若需要“远端处理成功”，必须在应用协议中设计 acknowledgment；若需要失败重试，还要设计 message id、去重和幂等性。

## 26.12 TCP 是 byte stream，不保留消息边界

两次 send：

```text
send("abc")
send("def")
```

接收方可能一次读到 `abcdef`，也可能读成任意片段。日志网络协议必须自行 framing：

- 固定长度；
- 长度前缀；
- delimiter，并定义 escaping；
- 自描述编码。

同时处理 partial send/recv。一次调用没传完不是异常现象，而是 stream API 的正常契约。

## 26.13 UDP 的不同故障模型

UDP 保留 datagram 边界，但通常不提供可靠送达、重传、顺序或去重。它也受 datagram 大小、IP fragmentation、socket buffer 和网络拥塞影响。

UDP 日志适合“低等待、允许损失、接收端能容忍乱序”的观测数据；不适合作为未经额外协议强化的关键审计事实。

选 TCP/UDP 不是背优缺点，而是用业务约束回答：

```text
可以丢吗？可以重复吗？需要有序吗？
允许阻塞生产者吗？断线积压放哪里？
接收端如何确认业务处理？
```

## 26.14 可靠传输逃不开重试悖论

考虑发送后连接断开：sender 不知道 receiver 是“没收到”还是“已经处理但 ACK 丢了”。

```text
不重试 → 可能丢
重试   → 可能重复
```

网络无法免费提供 exactly-once。常见设计是 at-least-once delivery 加 receiver 端幂等/去重；或接受 at-most-once 的丢失可能。

“exactly-once effect”通常需要唯一 ID、持久化去重状态、原子提交业务效果等更大系统协议，不是 socket 选项。

## 26.15 故障矩阵

| 完成点 | 进程 crash | OS crash | 掉电 | 远端故障 |
|---|---|---|---|---|
| async enqueue | queue 中消息可能丢 | 丢 | 丢 | 尚未发送 |
| formatter 完成 | 进程内 buffer 可能丢 | 丢 | 丢 | 尚未发送 |
| `fflush` 成功 | 通常已越过 stdio buffer | page cache 仍有风险 | 仍有风险 | 不适用 |
| `fsync` 成功 | 保证更强 | 依平台契约 | 依文件系统/设备契约 | 不适用 |
| local `send` 成功 | 未发送完/未确认数据有风险 | 有风险 | 有风险 | 不代表远端处理 |
| application ACK | 可确认远端协议步骤 | 仍取决于远端持久化协议 | 同左 | 需定义 ACK 含义 |

表格不是平台规范，而是提醒你必须把“成功点”与“故障类型”配对。正式系统应补充目标环境的精确文档和测试。

## 26.16 用证据观察每一层

可以组合工具建立因果证据：

```text
application timing/metrics  看 queue delay、drop、flush latency
strace/dtruss/truss          看 syscall 次数、返回值、errno
perf                         看 CPU、lock、scheduler hotspot
lsof/procfs                  看 fd 与文件关系
tcpdump/Wireshark            看网络包与重传
fault injection              模拟 slow sink、ENOSPC、断线、kill
```

工具看到的是特定运行轨迹，不等于一般证明；语言/系统契约给出一般边界，观测验证现实是否符合假设。

## 26.17 本章检验

1. `logger->flush()`、`fflush` 和 `fsync` 为什么不能互换？
2. 文件内容持久化和文件名/目录项持久化为何是两个问题？
3. rotating sink 为什么无法天然提供跨多个文件的 crash transaction？
4. TCP ACK 为什么不是远端业务 ACK？
5. 网络重试为何在丢失和重复之间制造两难？
6. async 能减少业务线程等待，为何不能提高慢磁盘的物理服务能力？

下一章回到产品语义：[27 日志系统到底承诺什么](27-logging-semantics.md)。
