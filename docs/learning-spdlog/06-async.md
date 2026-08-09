# 06：并发与异步日志

异步不是“自动更快”的开关，而是把调用线程的部分工作转移给后台线程，并引入队列容量、延迟、丢弃策略、关闭顺序和生命周期问题。本章先理解模型，再读实现。

## 6.1 同步与异步的边界

同步 logger：

```text
业务线程：过滤 → 参数格式化 → sink pattern 格式化 → I/O → 返回
```

异步 logger：

```text
业务线程：过滤 → 参数格式化 → 复制成可持久消息 → 入队 → 返回
                                                       │
后台线程：                         出队 → sink 格式化 → I/O
```

异步减少业务线程等待 sink I/O 的时间，但参数格式化和消息复制仍发生在前台。系统总工作量不一定减少，还增加了排队和同步开销。

适用场景通常是 sink 偶尔慢、允许一定延迟、并且希望降低业务线程尾延迟。低频日志或必须立刻确认写入的审计记录不一定适合。

## 6.2 创建与共享 thread pool

[include/spdlog/async.h](../../include/spdlog/async.h) 中，全局 async factory 会：

1. 从 registry 取得 thread pool；
2. 不存在时创建默认 `8192` 槽、`1` 个工作线程的 pool；
3. 创建 sink；
4. 创建 `async_logger` 并让它弱引用 pool；
5. 初始化并注册 logger。

可以在创建 async logger **之前** 配置：

```cpp
spdlog::init_thread_pool(32768, 1);
auto log = spdlog::create_async<spdlog::sinks::basic_file_sink_mt>(
    "async_file", "logs/async.txt");
```

先创建 logger 再替换全局 pool 会让已有 logger 仍关联旧关系或面临失效，不要把初始化顺序当作无关细节。

## 6.3 为什么 `async_logger` 重写两个 protected 函数

`logger` 的公共过滤和参数格式化逻辑仍被复用；`async_logger` 只重写：

- `sink_it_()`：不直接写 sinks，改为向 pool `post_log`；
- `flush_()`：不直接 flush，改为排入 flush 消息。

后台 worker 再调用 friend 接口：

- `backend_sink_it_()`：真正遍历 sinks；
- `backend_flush_()`：真正 flush。

这是一处很实用的继承：派生类保持 `logger` 对外契约，只替换“最终分发发生在哪个线程”。`async_logger final` 防止继续继承让并发语义更难推断。

## 6.4 队列消息必须拥有数据

同步 `log_msg` 的 payload 是借用 view，入队后调用者的格式缓冲已经销毁。`async_msg` 因此继承 `log_msg_buffer`，把 logger 名、payload 和 source location 字符串复制到内部 buffer，再让 views 指向这份自有存储。

```text
错误：queue → log_msg.payload ──> 已销毁的前台栈 buffer

正确：queue → async_msg/log_msg_buffer
                         ├─ owns buffer
                         └─ views 指回自己的 buffer
```

这是异步系统的普遍规则：跨线程/跨时间边界传递的数据必须有清晰且足够长的生命周期。把指向调用者栈的指针塞进队列通常是严重错误。

## 6.5 MPMC blocking queue

`mpmc` 表示 multiple producer, multiple consumer。其内部组合：

- `circular_q<async_msg>`：固定容量的环形结构；
- `mutex`：保护 head、tail 和存储；
- `push_cv_`：队列从空变为有数据时唤醒消费者；
- `pop_cv_`：队列从满变为有空间时唤醒生产者；
- atomic counters：记录丢弃/覆盖数量。

条件变量总与“条件谓词”一起用：

```cpp
pop_cv_.wait(lock, [this] { return !q_.full(); });
```

原因包括虚假唤醒和其他线程先一步改变状态。`wait` 会在等待期间释放 mutex，被唤醒后重新获取并检查谓词。

环形队列分配 `max_items + 1` 个槽，保留一个空槽来区分 `head == tail` 时究竟是空还是满。这是经典实现取舍：牺牲一个位置简化状态判断。

## 6.6 三种溢出策略

| 策略 | 队列满时 | 优点 | 风险/适用 |
|---|---|---|---|
| `block` | 生产者等待空位 | 不丢消息 | 慢 sink 会反压业务线程 |
| `overrun_oldest` | 覆盖最老消息 | 保留最新状态，不阻塞 | 丢历史，需监控 overrun counter |
| `discard_new` | 丢弃本条新消息 | 不阻塞、保留已有顺序 | 新事件不可见，需监控 discard counter |

默认 `async_factory` 使用 `block`；`async_factory_nonblock` 对应 `overrun_oldest`。`discard_new` 可通过相应 factory/template 或显式构造选择。

不存在适合所有业务的策略。先写清系统在过载时更不能接受“业务阻塞”还是“日志丢失”，再选择；并对丢弃计数建立监控。

## 6.7 worker 状态机与优雅结束

队列中不只有日志，还有三种消息类型：

```cpp
enum class async_msg_type { log, flush, terminate };
```

worker 循环 dequeue 后 switch：

- `log` → `backend_sink_it_()`；
- `flush` → `backend_flush_()`；
- `terminate` → 退出循环。

thread pool 析构时为每个工作线程排一个 terminate，再对所有 `std::thread` 调用 `join()`。`join` 保证析构返回前线程已停止，避免线程继续访问已销毁的 pool 成员。

terminate 也走阻塞入队，这是为了在队列满时等待并排在已有消息之后，从而尽量排空已有工作。错误的“设置 bool 然后立即销毁队列”可能丢数据或产生 use-after-free。

## 6.8 顺序性不是一句话

单个 worker 时，单个队列的出队顺序容易理解。多个 producer 的全局顺序取决于谁先成功入队，而不等于每个业务事件的真实时间顺序。多个 worker 又可能让两个 sink 写入操作并行完成。

要明确你需要哪种保证：

- 同一线程调用顺序；
- 所有线程按入队顺序；
- 最终文件写入完成顺序；
- flush 返回时之前消息是否都已写出。

不要从“线程安全”自动推导“绝对时序符合业务直觉”。

## 6.9 `_mt` 与 `_st`

异步并不意味着 sink 可选 `_st` 就一定安全。要看有几个 worker、该 sink 是否还被其他 logger/线程直接共享。项目例程和 factory 通常使用 `_mt` 作为安全默认。

- `_mt`：`base_sink<std::mutex>`，每次 sink 操作加锁；
- `_st`：`base_sink<null_mutex>`，锁操作为空。

只有能证明某 sink 始终由一个线程访问，或已有更外层同步时，才选择 `_st`。证明应写在设计/测试中，而不是凭“目前看起来只有一个线程”。

## 6.10 性能测量的基本纪律

比较同步与异步时至少记录：

- Debug 还是 Release；
- 消息大小和格式复杂度；
- producer 线程数；
- sink 类型、磁盘/终端环境；
- 队列容量、worker 数和 overflow policy；
- 测量的是调用延迟、吞吐量，还是所有消息真正落盘时间；
- 丢弃/覆盖计数是否为 0。

只测“循环调用结束”会偏爱异步，因为后台可能还没完成。若关心端到端时间，要 flush/shutdown 后再停表。`bench/` 是学习规范基准结构的入口，但 benchmark 不能代替正确性测试。

## 6.11 本章练习

1. 沿 `async_logger::sink_it_ → thread_pool::post_log → post_async_msg_ → process_next_msg_ → backend_sink_it_` 画一张带线程边界的图。
2. 把队列设得很小，用慢 callback sink 制造过载，分别观察三种策略。
3. 读取 `overrun_counter()`/`discard_counter()`，证明消息确实丢失，而不是只凭输出行数猜。
4. 解释 `async_msg` 为什么拥有 logger 的 `shared_ptr`，而 async logger 为什么只弱引用 pool。
5. 为 `circular_q` 写满、空、回绕、覆盖和 move 后状态测试。

完成标准：能够解释异步系统把哪些工作移走、哪些仍在调用线程；能针对业务的过载要求选择并说明 overflow policy。

经典教材延伸：[14 C++ 并发编程](14-cpp-concurrency.md)会用 data race、happens-before、condition variable predicate 和 atomic memory order 对本章实现做更严格的正确性分析。

下一章：[07 CMake：把源代码组织成可复用目标](07-cmake.md)。
