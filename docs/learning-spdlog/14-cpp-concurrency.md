# 14：用 C++ 并发经典教材的视角读异步日志

本章参考《C++ 并发编程实战》（C++ Concurrency in Action）等经典教材的主题体系，用 spdlog 实现讲解线程生命周期、C++ 内存模型、mutex、condition variable、atomic、任务队列和并发测试。内容为针对仓库的原创总结，不替代原书对语言规则的完整论述。

建议先完成 [06 并发与异步日志](06-async.md)。第 6 章回答“组件怎样工作”，本章进一步回答“为什么这在 C++ 内存模型下成立、怎样审查它是否正确”。

## 14.1 并发正确性的三个层次

读并发代码时分开检查：

1. **内存安全**：对象仍存活，指针/view 没悬空，没有越界。
2. **数据竞争安全**：冲突访问之间有同步，或对象是合适的 atomic。
3. **业务语义正确**：消息不乱丢、顺序满足需求、关闭时完成应完成的工作。

一个程序没有 data race，仍可能业务死锁、丢消息或顺序不符合要求；测试输出“看起来对”也不证明没有 data race。

## 14.2 C++ 中的数据竞争是未定义行为

简化定义：两个线程并发访问同一内存位置，至少一个是写，且两者之间没有语言认可的同步关系，就可能形成 data race；普通对象上的 data race 是未定义行为。

```cpp
// 错误示意
bool stop = false;

// thread A
while (!stop) { /* work */ }

// thread B
stop = true;
```

编译器不需要让 thread A 每次从内存重读 `stop`。把变量写成 `volatile` 也不建立 C++ 线程同步；`volatile` 主要处理特定可观察访问，不是通用线程工具。

可选方案取决于不变量：独立标志可用 `atomic<bool>`；多个状态要一致变化通常用 mutex；事件等待常用 condition variable/future 等。

## 14.3 happens-before：不要只想“时间上先后”

C++ 内存模型关心 happens-before 关系。若写操作 happens-before 另一个线程的读，后者才获得语言层面的可见性保证。

mutex 提供常见关系：线程 A 在 unlock 前的写，对随后成功 lock 同一 mutex 的线程 B 可见。condition variable 本身不是数据存储；共享状态仍由 mutex 保护，通知与等待共同完成协调。

队列的简化关系：

```text
producer 持 queue_mutex_ 写入 q_
        │ unlock
        │ synchronizes-with 后续 consumer lock
        ▼
consumer 持同一 mutex 读取/移动 q_ 元素
```

因此 `async_msg` 的内容在 consumer 中可见，不需要给它每个字段都改成 atomic。

## 14.4 mutex 保护的是不变量，不只是变量

`circular_q` 的 `head_`、`tail_`、vector 元素和 full/empty 关系共同构成队列不变量。`mpmc_blocking_queue` 用一个 `queue_mutex_` 把这些状态作为整体保护。

错误思路是“head、tail 各做 atomic 就线程安全”。即使单次读写原子，跨多个字段的逻辑仍可能看到不一致组合。无锁队列需要严谨算法、内存回收与 memory order 证明，不是把成员机械替换为 atomic。

写代码前先写不变量：

```text
0 <= logical size <= capacity
empty ⇔ head == tail
full ⇔ tail 的下一个位置 == head
只有持有 queue_mutex_ 才能读改 q_ 状态
```

锁的临界区应覆盖维持不变量所需的完整操作。

## 14.5 RAII 锁与异常安全

```cpp
std::lock_guard<std::mutex> lock(queue_mutex_);
q_.push_back(std::move(item));
```

`lock_guard` 不能复制，构造即加锁，析构即解锁。若 `push_back` 抛异常，栈展开仍会释放锁。

`unique_lock` 额外支持：

- 延迟加锁；
- 手工 unlock/relock；
- 移动所有权；
- condition variable 在等待时临时解锁。

灵活性也增加状态复杂度。只需要作用域锁时优先 `lock_guard`；要配合 `wait` 才使用 `unique_lock`。

## 14.6 condition variable 必须等待谓词

生产者在队列满时：

```cpp
std::unique_lock<std::mutex> lock(queue_mutex_);
pop_cv_.wait(lock, [this] { return !q_.full(); });
q_.push_back(std::move(item));
```

消费者在队列空时等待 `!q_.empty()`。为什么写 predicate：

- condition variable 允许虚假唤醒；
- 唤醒到真正获得 mutex 之间，其他线程可能先改变状态；
- notify 表示“状态可能变化了”，不是把一个许可永久交给某线程。

`wait(lock, pred)` 等价于概念上的循环：

```cpp
while (!pred()) {
    wait(lock);
}
```

谓词必须在保护该状态的同一 mutex 下检查，否则仍有 missed wakeup/数据竞争风险。

## 14.7 notify 放在解锁之后还是之前

当前非 MinGW 路径通常在临界区外 `notify_one()`：先修改状态并解锁，再唤醒，可减少被唤醒线程立刻阻塞在同一 mutex 的机会。

MinGW 分支的注释说明某环境中释放顺序曾导致死锁，因此在持锁时 notify。这提醒我们：

- 两种顺序在满足谓词协议时通常都可正确；
- 性能与平台实现可能影响选择；
- 跨平台并发库必须以真实测试和已知平台行为为证据；
- 不要为了“统一风格”删除看似奇怪但有明确原因的分支。

## 14.8 为什么这里可以用 `memory_order_relaxed`

logger 和 sink 的 level 是 atomic，读取形式类似：

```cpp
level_.load(std::memory_order_relaxed);
```

relaxed 保证这次读写本身原子，不建立其他普通数据的同步顺序。这里 level 只是独立数值门槛：代码不依赖“看到新 level 的同时必须看到另一组对象初始化”，所以 relaxed 足够。

反例：

```cpp
data = 42;                         // 普通写
ready.store(true, relaxed);        // 发布标志

if (ready.load(relaxed)) {
    use(data);                     // 不保证由 ready 发布 data
}
```

这种“通过标志发布其他数据”的模式通常需要 release store 与 acquire load，或 mutex。不要因为项目某处用了 relaxed，就把所有 atomic 都照搬 relaxed；memory order 来自同步需求证明。

## 14.9 atomic 不是小型 mutex

atomic 适合单个可原子操作的状态/计数，例如 level、discard counter。它不自动保护：

- `vector` 扩容；
- “检查为空然后 pop”这样的复合操作；
- 多字段一致性；
- 被 atomic 指针指向对象的内部成员。

`discard_counter_.fetch_add`（或 `++`）可用 relaxed，因为只要求计数原子累加；若它参与任务完成协议，就需重新分析顺序。

atomic 还可能并非 lock-free。`is_lock_free()`/`is_always_lock_free` 描述实现能力，但“lock-free”也不等于更低延迟或无饥饿。

## 14.10 `shared_ptr` 的并发边界

多个独立 `shared_ptr` 副本可以在不同线程增减引用计数，控制块操作会被安全协调。但：

```cpp
auto p = std::make_shared<MyObject>();
// p 的引用计数安全 ≠ p->mutable_field 的访问安全
```

异步队列让每条 `async_msg` 强拥有 originating logger，因此消息处理前 logger 不会析构。sink 内部可变状态仍需 `_mt` mutex 或单线程约束。

同一个 `shared_ptr` 变量若被多个线程同时赋值/重置，也不能只凭控制块安全而放任；要用各自副本、mutex，或适合语言版本的 atomic shared pointer 操作。

## 14.11 `enable_shared_from_this` 的前置条件

`async_logger::sink_it_()` 调用 `shared_from_this()` 把自身 shared pointer 放进队列。它要求该对象已经由 `shared_ptr` 管理。

下面做法有问题：

```cpp
spdlog::async_logger logger(...); // 栈对象
logger.info("x");                // shared_from_this 无有效控制块
```

factory 使用 `make_shared<async_logger>` 正是正确创建协议的一部分。一个类型若依赖 `shared_from_this`，API/工厂应让错误构造尽量难发生，并测试误用行为。

## 14.12 线程所有权、join 与 detach

`thread_pool` 的 `vector<std::thread>` 拥有工作线程句柄。析构顺序：

1. 每个 worker 对应一个 terminate 消息；
2. terminate 以 block 策略排队，排在已有任务后；
3. 对所有 thread 调用 `join()`；
4. 析构其余队列/成员。

`join()` 是生命周期屏障：返回后 worker 不会再访问 `this`。如果一个 joinable `std::thread` 在析构时仍未 join/detach，标准库会终止程序。

`detach()` 不是“自动管理”。它切断 thread handle 与执行线程的关系，之后很难证明线程不会访问已销毁对象。库中的后台线程通常应有明确 stop + join 协议。

## 14.13 terminate 消息与关闭协议

用队列消息表达终止有两个优点：

- worker 只需在一个 dequeue 状态机里处理 log/flush/terminate；
- terminate 排在先前任务后，有机会完成已入队工作。

但审查时还要问：

- 析构同时是否仍允许 producer 入队？
- 多个 worker 是否每个都收到 terminate？
- sink 抛异常会不会使 worker 提前退出？
- 队列满时 terminate 能否最终入队？
- logger 与 pool 销毁顺序怎样防止 use-after-free？

“有 terminate 枚举”不自动等于关闭协议完备；必须结合外部生命周期约束。

## 14.14 Backpressure 是系统稳定性机制

有限队列把资源上限写进系统。若生产速率长期高于消费速率，任何系统最终只能：

- 阻塞/减慢生产者；
- 丢弃一些工作；
- 把积压转移到其他有限资源；
- 扩容消费者，但仍受下游瓶颈限制。

spdlog 的三种 overflow policy 正是前三种取舍。无界队列看似不阻塞不丢，实际上可能把过载转成无限内存增长和最终进程崩溃。

选择策略时写出 SLO：允许业务线程最多阻塞多久、允许丢哪些级别、怎样告警、退出时等多久。策略名称不能替代需求。

## 14.15 锁粒度与慢操作

`base_sink::log()` 持 mutex 调用整个 `sink_it_()`，通常包含 pattern 格式化和 I/O。好处：

- formatter 与 sink 状态简单；
- 一条消息不会与另一条在同一 sink 内交错；
- 派生类不易忘记同步。

代价：慢磁盘/网络期间其他线程等待；复杂 callback 若重入同一 sink 可能死锁。缩小临界区也不总正确：若先解锁再写，同一文件/stream 的消息可能交错，formatter 可变状态可能竞争。

优化前要写出必须原子保持的行为，再考虑复制状态、专用 worker、分片 sinks 或批处理。

## 14.16 死锁的四类条件与本项目审查点

经典死锁分析关注：互斥、持有并等待、不可抢占、循环等待。实战中画锁顺序图：

```text
thread A: registry mutex → sink mutex
thread B: sink mutex → callback → registry mutex
```

如果两条路径真实存在，就可能成环。审查点：

- 持锁时调用用户 callback；
- 持 sink lock 时进行网络 I/O/错误 handler；
- registry 迭代时调用 logger 方法；
- 多个 dist sink 形成嵌套锁；
- getter 再次锁住已经持有的非递归 mutex。

常用原则：固定全局锁顺序；不要在持锁时调用未知用户代码；用 `std::scoped_lock`（C++17）同时锁多个 mutex；尽量让临界区边界清晰。

## 14.17 假共享与争用

两个线程即使修改不同 atomic，若它们位于同一 cache line，缓存一致性仍可能让 cache line 在 CPU 核之间反复转移，这叫 false sharing。计数器、head/tail 和热点 level 变量都可能涉及这类性能现象。

不要在没有 profile 的情况下到处加 padding：

- cache line 大小依平台变化；
- padding 增加对象体积，可能损害整体 cache；
- 真正瓶颈可能是 sink I/O 或 mutex，而非 false sharing。

先用多线程 benchmark/perf 找到共享缓存热点，再考虑 `hardware_destructive_interference_size`（可用性依标准库/语言版本）或数据分片。

## 14.18 并发测试怎样减少偶发性

坏测试：启动线程，固定 sleep 100 ms，然后猜工作应该完成。机器负载变化就会 flaky。

更好的同步点：

- join；
- condition variable 等待明确谓词；
- promise/future；
- barrier/latch（较新 C++ 标准）；
- pool 析构的排空语义；
- 有超时的等待，失败时打印状态而不是永久卡住。

测试内容应覆盖：

- 多 producer 总数量；
- 小容量队列反复满/空；
- shutdown 与仍有 pending message；
- overflow counters；
- sink 抛异常；
- pool 先销毁；
- 多次创建/销毁，放大时序窗口。

然后用 TSan。TSan 的一次全绿不证明所有交错都被执行，但发现报告时必须认真分析冲突访问与同步链。

## 14.19 从锁队列到无锁算法前要补什么

锁队列可用 mutex 的 happens-before 和 RAII 直接推理。无锁队列还需要理解：

- acquire/release 与 release sequence；
- compare-exchange 的成功/失败 memory order；
- ABA；
- 对象生命周期与安全内存回收；
- lock-free、wait-free、obstruction-free 的不同进展保证；
- 伪共享和退避；
- 每个平台的原子能力。

对初学者，正确的 mutex + condition variable 队列比未经证明的无锁队列更有工程价值。先完成第 10 章 mini-spdlog 的锁队列和测试，再学习成熟无锁实现。

## 14.20 本章分层练习

### 基础：给每个共享状态找保护者

列出 `mpmc_blocking_queue` 的每个成员，标注由 mutex、atomic、构造后只读中的哪一种保护。对任何“都不是”的可变成员给出风险。

### 中级：手写有界队列

只用 `deque + mutex + 两个 condition_variable` 实现：

```cpp
bool push(T value); // 满时阻塞；关闭后返回 false
bool pop(T &value); // 空时阻塞；关闭且空时返回 false
void close();
```

先写状态机和谓词，再写代码。测试 close 时的 producer/consumer、虚假唤醒等价情况和满/空反复切换。

### 中级：证明 relaxed 的适用边界

1. 给 level atomic 写多线程读写测试。
2. 说明这个测试不能单独证明 memory order 正确。
3. 写出它不发布其他数据的源码证据。
4. 构造“ready 发布 data”的反例，解释为什么需要 acquire/release 或 mutex。

### 进阶：锁图与重入

写一个 callback sink，使 callback 再调用同一 logger。先预测调用栈和锁，再用超时保护的测试观察是否死锁。不要把可能卡死的实验直接放进无超时 CI。

### 工程：过载报告

在不同 producer 数、queue size、worker 数和策略下测：

- p50/p99 调用延迟；
- 端到端完成时间；
- overrun/discard；
- CPU 与内存；
- sink 实际消息数。

写结论时给 workload 和环境，不说“异步快 3 倍”这种无上下文结果。

## 14.21 复述检查

不看文档回答：

1. data race、race condition、业务顺序错误有什么区别？
2. condition variable 为什么必须配 mutex 和 predicate？
3. level 用 relaxed 为什么合理，ready/data 发布为什么不同？
4. shared_ptr 线程安全具体保证到哪里？
5. async message 为什么强拥有 logger，logger 为什么弱引用 pool？
6. terminate + join 建立了什么生命周期边界？
7. 无界队列为什么不是解决 backpressure？
8. sink mutex 保护了什么不变量，又带来什么延迟代价？

下一章：[15 经典教材融合学习计划](15-classic-books-roadmap.md)。
