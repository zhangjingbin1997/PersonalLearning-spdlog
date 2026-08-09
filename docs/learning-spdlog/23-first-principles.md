# 23：第一性原理——把 C++ 工程还原成七个基本问题

“深入本质”不是看到更多类名，而是用少量可迁移的模型解释大量现象。本章给出七个基本问题：信息是什么、状态怎样变化、谁有权限、顺序怎样建立、资源为何有限、失败发生在哪里、抽象承诺到哪一层。

## 23.1 程序的本质之一：状态转换

一个对象可看成状态集合 S 和操作引起的转换：

```text
state --operation(input)--> new_state + output/error
```

例如 TCP client：

```text
Disconnected(socket=-1)
  --connect success--> Connected(fd>=0)
  --connect failure--> Disconnected + exception

Connected
  --send success--> Connected
  --send failure--> Disconnected + exception
  --close/destructor--> Disconnected
```

这比“类里有几个函数”更接近本质。任何分支都应落在合法状态，异常路径也不能跳出状态机。

### 不变量

不变量是每个 public operation 边界都必须为真的命题：

```text
tcp_client: socket_ == -1 或它拥有一个应被 close 的 fd
circular_q: 0 <= size <= capacity
log_msg_buffer: views 始终指向自己的 buffer
```

代码审查与测试本质上是在证明/反驳这些命题。

## 23.2 程序的本质之二：信息的拥有与借用

内存地址只是位置；“谁保证内容仍存在”才是生命周期问题。

```text
owner: 决定对象何时销毁
borrower: 在 owner 保证的时间窗内使用
view: 地址 + 长度，不延长底层生命
```

同步 `log_msg` 借用 logger name 和格式 buffer，因为整个 sink 调用被包含在 owner 生命周期内。异步消息跨越调用边界，因此要把字符变成自己的状态。

所有权不是智能指针语法，而是权限协议：

- unique_ptr：唯一销毁权限；
- shared_ptr：多个参与者共同延长生命；
- weak_ptr：观察但无权延长；
- reference/view/raw pointer：通常只是借用，必须另有证明。

## 23.3 程序的本质之三：契约

一个接口的完整契约至少包含：

```text
前置条件：调用前必须成立
后置条件：成功后保证什么
不变量：调用前后始终成立
失败条件：何时错误、怎样报告
并发条件：哪些调用可并发
生命周期：参数/返回值拥有还是借用
复杂度：成本上界/期望
```

例如 `circular_q::front()` 的前置条件是非空；源码用注释而非运行时检查表达。调用空 front 是调用者违约，不是容器必须返回某个默认值。

`get_default_raw()` 的契约明确禁止与 `set_default_logger()` 并发。一个函数“返回得快”往往是把同步责任转给使用者。

## 23.4 程序的本质之四：并发是偏序，不是单一时间线

单线程有明确 sequenced-before；多线程只有部分事件通过同步形成 happens-before。没有关系的事件不能按人类墙钟直觉推断可见性。

```text
producer: write message → unlock queue mutex
                              │ synchronizes-with
consumer:                 lock queue mutex → read message
```

这条边让 message 写对 consumer 可见。notify 只是唤醒机制，真正的数据可见性依赖 mutex/atomic 建立的语言关系。

“先执行了”若没有语言同步，不足以证明另一个线程能正确看见。

## 23.5 程序的本质之五：所有资源都有限

CPU、内存、文件描述符、线程、queue slots、磁盘、网络带宽都有上限。当到达速率 λ 长期大于服务速率 μ：

```text
积压增长 → queue 满 → 阻塞、丢弃、外溢或崩溃
```

不存在靠“异步”消灭瓶颈。异步只是加入有限缓冲并改变等待发生在哪里。

稳定系统通常要求长期 λ < μ，并能承受有限 burst。队列越大，能吸收的 burst 越大，但过载时消息等待更久、占用更多内存、关闭 drain 更慢。

## 23.6 程序的本质之六：故障模型决定保证

讨论“可靠”前先问防哪种故障：

- 函数返回错误；
- sink 抛异常；
- 线程停止；
- 进程崩溃；
- OS 崩溃；
- 掉电/设备故障；
- 网络分区；
- 接收端收到但未处理；
- 重试导致重复。

`fflush`、`fsync`、TCP ACK、应用 ACK 分别跨越不同边界。没有故障模型，“绝不丢日志”没有可验证含义。

## 23.7 程序的本质之七：抽象隐藏细节，也隐藏保证边界

`logger->info` 隐藏 fmt、mutex、stdio/system call，但调用者仍需知道关键语义：可能过滤、可能阻塞、可能丢弃、可能失败、flush 到哪层。

好的抽象隐藏**机制细节**，保留**决策所需的契约**。如果抽象让使用者误以为 TCP send 等于远端持久化，就是危险泄漏。

## 23.8 一个日志事件的七层模型

```text
1 事件产生：业务值和时间点
2 表示：格式参数 → payload
3 筛选：compile/runtime/logger/sink levels
4 排队：同步直达或 async bounded queue
5 呈现：pattern formatter
6 传输：stdio/file/socket/syslog
7 保存/消费：page cache、设备、远端服务
```

每层有不同对象、线程、失败与保证。不要把“第 4 层入队成功”说成“第 7 层完成”。

## 23.9 正确性的三种命题

- **Safety**：坏事不发生，例如不越界、不重复 close、不 data race。
- **Liveness**：好事最终发生，例如有数据时 worker 最终处理、shutdown 最终返回。
- **Ordering**：事件之间满足要求，例如同一 queue 的逻辑 FIFO。

mutex 常帮助 safety，不自动保证 fairness/liveness；线程可能长期抢不到锁。FIFO queue 保证 dequeue 顺序，也不保证多个 worker 完成 I/O 的顺序。

## 23.10 性能的本质：工作、关键路径与瓶颈

总工作量 Work 与单次响应的关键路径 Span 不同。async 可能不减少 Work，却缩短业务线程 Span：

```text
sync span = format args + lock + pattern + I/O
async caller span = format args + own-copy + queue
async total work = caller work + queue sync + worker pattern/I/O
```

吞吐最终受最慢稳定阶段限制。优化非瓶颈只会让数据更快到达瓶颈。

## 23.11 API 设计就是分配证明责任

`basic_file_sink_mt` 在类型中承担内部同步证明；`_st` 把“不会并发调用”的证明交给使用者。返回 shared_ptr 让 lifetime 证明由引用计数协议承担；返回 raw pointer 把证明交回调用者。

每次追求更低开销，都要问：省掉的检查/锁/复制由谁证明安全？如果答案是“大家小心”，接口风险被放大。

## 23.12 本质分析模板

分析任意组件时填写：

```text
状态：
操作与状态转换：
不变量：
所有者/借用者：
同步边/linearization point：
容量与复杂度：
失败模型：
成功真正保证到哪层：
明确不保证什么：
测试/工具证据：
```

后续章节都使用这套模板。

下一章：[24 C++ 抽象机与未定义行为](24-cpp-abstract-machine.md)。
