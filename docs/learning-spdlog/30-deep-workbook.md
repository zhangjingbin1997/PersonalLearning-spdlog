# 30：本质层实验册——证明、反例、故障注入与设计答辩

第 22 章训练“会构建、会实现、会测试”；这一章训练“能证明、能证伪、能说清保证边界”。每个实验不以代码行数评分，而以命题是否准确、证据是否支持命题、结论是否主动收窄评分。

## 30.1 统一实验档案

建议为每个实验保存：

```text
deep_labs/labXX/
├── CLAIM.md          # 命题、前提、未保证
├── CMakeLists.txt
├── src/
├── tests/
├── evidence/         # 命令、日志、trace、图表
└── CONCLUSION.md     # 反例和修正后的结论
```

`CLAIM.md` 模板：

```text
问题：
初始猜想：
精确命题：
前置条件：
状态与不变量：
所有权/lifetime：
同步边/linearization point：
失败模型：
明确未保证：
证据计划：
```

`CONCLUSION.md` 必须回答：证据是否只能支持一个运行轨迹？是否发现了更短反例？原命题要怎样收窄？

## 30.2 证据强度阶梯

证据不是同样强：

```text
一次正常运行
  < 大量/边界测试
  < sanitizer / syscall trace / fault injection
  < 源码不变量 + C++/OS 契约推导
  < 形式化模型/穷举小状态空间（适用时）
```

更高一层也不能完全替代低层现实验证。例如语言证明无法证明目标设备固件正确，跑一亿次也不能证明不存在某个调度反例。

# Level P：对象与抽象机

## Lab 1：画出三个生命周期区间

### 任务

分别对以下情况画 owner lifetime 与 view use interval：

1. 同步 logger 格式 buffer → `log_msg.payload`；
2. async logger caller buffer → queued `log_msg_buffer`；
3. 自定义 sink 保存 `string_view` 到成员供以后读取。

### 验收

- 每张图标出构造、move/copy、消费和析构；
- 用区间包含关系判断安全；
- 第 3 项分别给出 owning copy 与外部 lifetime contract 两种修复；
- 能解释为何“指针非 null”无法证明对象仍存在。

### 参考推导

第 1 项 use interval 被局部 buffer lifetime 包含；第 2 项 caller lifetime 不覆盖 worker，但 owning message 重建包含关系；第 3 项若没有额外所有权则存在调用返回后的反例。

## Lab 2：move 后重新绑定内部 view

### 任务

实现缩小版：

```cpp
struct owned_view {
    std::array<char, 64> storage; // 故意使用对象内部存储
    std::size_t size;
    std::string_view view;
};
```

先让编译器生成默认 move：array 的字符被移动/复制到目标对象，但 view 中的地址值仍指向源对象内部，因此能确定性地暴露错误。随后实现正确 move constructor/assignment 并保持：

```text
view.data() ∈ [storage.data(), storage.data() + storage.size()]
```

### 验收

- 测 empty、完整 view、子区间 view，并在 move 后销毁源对象；
- move construction、move assignment、自赋值策略都说明；
- ASan/UBSan 运行；
- 能将结论映射到 `log_msg_buffer::update_string_views()`。

### 注意

不要以“一次 move 后地址恰好不变”当正确性证明。再把 array 换成 vector/string 做对照：某次 heap buffer 被转移后测试可能碰巧通过，small-buffer 情况却可能失败。正确类不应依赖这种偶然，除非成员类型的正式契约足以证明地址和 view offset 都仍正确。

## Lab 3：用优化构建观察 UB

### 任务

准备三个独立小程序：越界、use-after-scope、无同步 data race。分别以 `-O0`、`-O2`、ASan/UBSan、TSan（分开）构建运行。

### 验收

报告只得出以下类型结论：

- sanitizer 在某轨迹检测到某违规；
- 不同优化下观察结果不同；
- 未报告不证明不存在；
- 标准层面的 UB 结论不依赖是否崩溃。

### 安全边界

这些程序只操作测试进程内存，不读写真实数据。data-race test 设置进程级超时，不能用 volatile 伪装修复。

# Level C：并发证明

## Lab 4：容量为 1 的 queue 状态机

### 任务

不用先写线程，把 capacity=1 的 queue 建模成状态：

```text
Empty
Full(x)
```

列出 blocking enqueue、dequeue、overrun_oldest、discard_new 的所有合法转换；再把实现映射到 `mpmc_blocking_queue`/`circular_q`。

### 验收

- 每个操作有 precondition、postcondition、linearization point；
- 说明 condition variable predicate；
- 说明 discard/overrun counters 属于哪个状态转换；
- 构造一个去掉 predicate 或把检查移出锁后的最短竞态。

### 进阶

把 capacity 扩为 2，枚举带 ID 的短操作序列，检查 FIFO 与数量守恒。可以自己写小 model checker，但模型和真实实现之间的对应必须写清。

## Lab 5：手写 happens-before 图

### 任务

为“一条 async message 从 producer 到 worker”标出：

```text
ordinary writes
mutex lock/unlock
condition predicate
queue move
worker read
```

### 验收

- 使用 sequenced-before、synchronizes-with、happens-before 三类边；
- 解释 notify 不承担 payload 可见性的核心证明；
- 删除 mutex 后指出哪一对 conflicting actions 成为 data race；
- 区分对象 lifetime 证明与内存可见性证明。

### 参考推导

producer 构造/复制 message 的写 sequenced-before queue mutex unlock；consumer 成功 lock 同一 mutex 与之建立同步，随后 move/read 可见。message 自拥有解决的是“对象还在”，mutex 解决的是“跨线程有序可见”，二者缺一不可。

## Lab 6：三种 overflow 的可观测语义

### 任务

用 gate sink 暂停 worker，确定性填满一个很小的 async queue，然后分别触发 block、overrun_oldest、discard_new。

### 验收

- block 用 timeout 证明 producer 仍在等待，解除 gate 后完成；
- 另两种检查最终 ID 集合和相应 counter；
- 不用 `sleep(100ms)` 猜调度，使用 barrier/latch/condition variable 建立阶段；
- 报告 accepted、processed、dropped 的守恒关系。

### 需要回答

哪个策略更适合审计、交互请求、实时 telemetry？答案必须包含过载持续时间、最大可接受延迟和丢失价值，而不是单纯选一个枚举。

## Lab 7：shutdown 的前提与反例

### 任务

分三次验证：

1. 停止 producer → drain → shutdown 正常完成；
2. sink 被 gate 暂停时 shutdown 等待，解除后完成；
3. 将“producer 与 shutdown 并发”写成禁止的反例分析，不在同一进程制造 use-after-free。

### 验收

- 正常协议画时序图；
- 写出四个 liveness 前提；
- blocked sink 测试有外部 timeout；
- 解释 destructor 不能抵抗 kill -9/掉电；
- 给应用设计 `Running → Stopping → Draining → Stopped` 状态机。

### 进阶

设计 `try_log()`：Stopping 后拒绝新消息并返回明确结果。讨论这是否需要 atomic state、mutex，及它与 queue enqueue 间如何避免 check-then-act race。

## Lab 8：证明 relaxed atomic 是否足够

### 任务

选择 level 或 discard counter 的 relaxed atomic，写出它不负责发布哪些其他状态，然后设计一个需要 release/acquire 的对照例子。

### 验收

- 原例证明只依赖 atomic 自身值；
- 对照例通过 flag 发布普通 data，画 release/acquire HB；
- 说明 `memory_order_relaxed` 仍是 atomic，不是普通 data race；
- 说明 memory order 强弱不能代替对象 lifetime。

# Level F：失败与可靠性

## Lab 9：多 sink partial delivery

### 任务

构造三个 sinks：recording A、throwing B、recording C。测试 B 位于不同顺序，并记录 A/C、error handler 和 caller 观察结果。

### 验收

- 先从源码宏配置预测，再运行；
- 区分 sink level rejection 与 sink failure；
- 证明不存在 rollback；
- 设计一个产品可接受的错误策略，并明确它仍不保证什么。

### 进阶

假设三者必须原子成功，写出 prepare/commit/recovery 所需额外状态。通常你会发现应该把关键事件交给事务系统，而不是继续扩张普通 logger。

## Lab 10：formatter 配置的异常保证

### 任务

实现 custom formatter：第 N 次 `clone()` 抛异常；为三个 sinks 调 `logger::set_formatter()`，观察异常后各 sink 输出格式。

### 验收

- 识别第一次 externally visible mutation；
- 区分 basic guarantee、strong guarantee、no-throw guarantee；
- 给出 strong 版本算法草图：先完成全部 clone，再提交；
- 分析提交阶段 `sink->set_formatter` 自身若仍可能失败怎么办。

### 本质问题

“先 prepare 全部”只在 commit 操作不抛或可 rollback 时足以获得 strong guarantee。跨多个任意对象的事务比复制 vector 更复杂。

## Lab 11：用 syscall trace 区分 flush 与 fsync

### 任务

运行最小 file logger：写一条、调用 logger flush、关闭。用目标平台可用的 syscall tracer 记录 `write`/相关 stdio 底层写入、`fsync`/`fdatasync`、close。

### 验收

- 保存完整命令、OS、文件系统和 spdlog 构建模式；
- 源码路径指出 `file_helper::flush()` 与 `sync()`；
- trace 说明“本次运行实际调用什么”，不把未观察到 syscall 推广到所有平台；
- 分别写进程 crash、OS crash、掉电下的保证边界。

### 进阶

写一个明确调用更强 sync 的实验 sink，仅用于学习。测每条 sync 与批量 sync 的 latency distribution，说明可靠性/吞吐权衡。

## Lab 12：rotation 故障状态机

### 任务

把 3 代文件轮转拆成 close/remove/rename/reopen 操作，在每个操作后假设 crash，枚举可能的文件集合。

### 验收

- 正常路径有状态转换图；
- 至少列 5 个 crash point；
- 区分“文件内容”“目录命名”“内存 cached size”；
- 不声称单次 rename 原子就使整轮 rotation 原子；
- 给出启动恢复/保守清理策略草图。

### 进阶

在临时目录用子进程执行 rotation，在已知阶段强制退出，父进程检查文件集合。不得对项目目录或真实日志做破坏性测试。

## Lab 13：TCP application ACK 协议

### 任务

用本地 loopback 写最小长度前缀协议：

```text
frame = length + message_id + payload
ack   = message_id + status
```

server 可在“收到后”“处理后”“持久化模拟后”三个位置发送 ACK，由配置选择。

### 验收

- client 正确处理 partial send/recv；
- frame 有最大长度与 malformed input 处理；
- 连接在处理后、ACK 前断开时，说明 retry 会造成何种重复；
- server 使用 message ID 去重；
- 明确模拟持久化不是实际掉电保证。

### 需要回答

TCP ACK、server application ACK、durable commit ACK 三者跨越的边界分别是什么？若 dedup state 自己在内存里，进程重启后 exactly-once effect 为什么消失？

# Level A：架构与性能答辩

## Lab 14：把 logging policy 从业务代码移到 composition root

### 任务

先写一个坏版本：三个业务类各自创建 file logger、读环境变量、设 pattern。再重构为入口统一组装，通过窄接口/依赖注入传入。

### 验收

- 业务单元测试不打开文件、不访问全局 registry；
- production 和 test 配置只替换 composition；
- ownership/shutdown 顺序明确；
- 说明是否需要 logger interface，避免只为 mock 制造空洞抽象。

### 变化测试

新增 JSON sink、将 sync 改 async、禁止某敏感字段。记录每次变化触及哪些文件。用 change surface 而不是类数量评价重构。

## Lab 15：反驳“异步一定更快”

### 任务

对 sync 与 async 设计 workload matrix：

```text
1 / N producers
fast null sink / delayed sink / file sink
short / long payload
block / overrun / discard
steady rate / burst
```

### 验收

至少报告：

- caller latency p50/p95/p99/max；
- accepted/processed/dropped；
- queue depth/overrun；
- shutdown drain time；
- CPU 与总 elapsed；
- compiler、优化级别、机器与样本方法。

### 推导要求

用 Work/Span 与 λ/μ 解释，而不是只贴表格。指出 async 何时只是移动等待，何时 queue 吸收 burst，何时复制/同步反而增加总工作。

## Lab 16：找到真正的瓶颈再优化

### 任务

从一个慢 workload 出发，提出三个候选瓶颈：fmt、sink mutex、syscall/device。每次只改变一个变量并收集 profiler/trace 证据。

### 验收

- 优化前后结果数量和语义相同；
- 有 flame graph/profile 或 syscall count；
- 失败的优化尝试也记录；
- 最终结论区分 CPU time、wall time、caller latency 与吞吐。

### 禁止答案

不能只用“少用 virtual”“全部 lock-free”“换最快容器”作为建议。必须说明被优化路径占总成本的比例和新引入的正确性责任。

## Lab 17：CMake usage requirement 证明

### 任务

建立库 `mini_log` 和两个独立 consumers。让它通过 target 传播 C++ standard、include path、一个 ABI 相关 compile definition 与线程依赖；安装后用 `find_package` 消费。

### 验收

- source tree 与 install tree 各跑一次 consumer test；
- verbose command 证明属性来自 target；
- 故意把一项 PUBLIC 改 PRIVATE，保存失败证据并解释依赖图；
- package 不硬编码本机绝对路径；
- Debug/Release 或不同工具链兼容边界有说明。

## Lab 18：源码审查答辩

### 任务

从第 29 章未覆盖的对象选择一个：backtracer、periodic worker、daily sink、dist sink、dup filter sink 或 tcp client。准备十分钟答辩，只允许一张状态图和一张证明表。

### 验收

必须包含：

```text
职责与明确非职责
状态与不变量
ownership graph
concurrency contract
failure model
hot path cost
至少两个反例
至少一种动态证据
一次可测试的改进建议
```

听众随机删除一个前提，你要能说明结论如何失效。

# Capstone：设计“可恢复日志代理”，不要假装 exactly-once

## 30.3 需求

在普通 spdlog sink 前设计一个教学用本地代理：

- 业务进程将带 message ID 的 framed event 发给代理；
- 代理先追加本地 WAL，再按批发送远端 mock server；
- server 按 message ID 去重；
- 可在业务进程、代理、server 任一阶段注入 crash；
- recovery 后继续处理未确认事件；
- 明确允许的重复窗口与数据丢失边界。

这不是生产级实现任务，重点是协议与证明。所有文件放临时目录，网络只用 loopback。

## 30.4 必须先写的设计文档

在写代码前提交：

```text
failure model
event identity and ordering scope
WAL record format + checksum + version
append/flush/sync policy
ACK meaning
retry/backoff
dedup state lifetime
startup recovery
shutdown protocol
bounded resources and overload policy
privacy/retention
```

## 30.5 状态机

至少区分：

```text
Created
AcceptedInMemory
AppendedToWal
DurabilityBarrierPassed
Sent
RemoteProcessed
Acknowledged
Reclaimable
```

根据你选择的 ACK 和 sync 策略，某些状态可以合并，但必须证明。不要把“send returned”直接连到 “RemoteProcessed”。

## 30.6 故障注入矩阵

至少覆盖：

| 故障点 | 重启后预期 | 潜在重复 | 潜在丢失 |
|---|---|---|---|
| append 前 crash | event 可能不存在 | 否 | 取决于业务 ACK |
| append 后 sync 前 | 依持久化策略 | 可能 | 可能 |
| sync 后 send 前 | 从 WAL 重发 | 是 | 按模型应否 |
| remote process 后 ACK 前 | 重发并去重 | 是 | 不应因该点丢 |
| ACK 后 reclaim 前 | 可再次恢复并去重 | 是 | 不应丢 |

实际预期由你的协议填，不允许照抄表中模糊词。

## 30.7 验收

- 正常、短写、断连、duplicate、截断尾记录都测试；
- queue/WAL 有容量与过载策略；
- shutdown 有停止输入、drain、timeout 与恢复方案；
- server dedup state 若不持久，明确重启语义；
- 用 syscall/network trace 验证关键边界；
- 不使用“绝不丢”“绝不重复”，除非限定范围并给出完整证明；
- 最终写一页“当前系统仍然不能保证什么”。

## 30.8 评分量表

每项 0～4 分：

| 维度 | 0 分 | 2 分 | 4 分 |
|---|---|---|---|
| 命题 | 只有“能跑” | 有局部结论 | 边界、前提、未保证准确 |
| 不变量 | 未写 | 写出但未映射代码 | 所有转换含失败路径均检查 |
| 并发 | 靠 sleep/直觉 | 有锁和测试 | HB、线性化、liveness 前提完整 |
| lifetime | 只说智能指针 | owner 图基本正确 | 跨边界借用/拥有逐项证明 |
| I/O | 把 flush 当落盘 | 区分部分层次 | 故障模型、平台边界、trace 对齐 |
| 测试 | happy path | 含边界 | 确定性同步、故障注入、sanitizer |
| 性能 | 只有平均值 | 有吞吐/延迟 | 分布、丢弃、workload、瓶颈证据 |
| 架构 | 堆模式名 | 职责基本分开 | 变化/失败场景验证依赖边界 |
| 表达 | 无法复现 | 有命令 | 他人可复现且结论不过度推广 |

达到 25 分：能完成有指导的工程任务；达到 31 分：已具备独立审查小型 C++ 基础设施的框架；达到 35 分以上：尝试对真实 issue/PR 写一份源码与测试并重的分析。

## 30.9 最终口试题

如果能脱稿回答以下问题，并能马上指出源码证据，你已经从“会调用库”迈向“能理解系统”：

1. 一条日志在哪个瞬间成为 owning value？
2. queue 的 FIFO、sink 的串行和文件的持久化为什么是三个不同命题？
3. 删除哪条 happens-before 边会产生 data race？
4. shutdown 证明依赖什么环境公平/进展假设？
5. multi-sink 为什么不是 transaction？
6. `fflush`、`fsync`、TCP ACK、application ACK 的保证边界依次在哪里？
7. cache 的 source of truth、invalidations 和 stale cost 分别是什么？
8. 一个优化省掉的锁/复制由谁承担新的证明责任？
9. CMake target 怎样影响 C++ 的 ODR/ABI 世界？
10. 你会把关键审计事件和普通诊断日志设计成同一条管线吗，为什么？

回到总目录：[学习路线](README.md)。如果某题只能背答案，请回到 [23 第一性原理](23-first-principles.md)，再用 [29 源码证明](29-source-code-proofs.md) 对另一个组件独立完成一次推导。
