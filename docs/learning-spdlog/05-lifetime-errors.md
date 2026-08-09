# 05：所有权、生命周期与错误处理

C 程序中很多严重问题来自“谁释放、何时释放、失败后走哪条路径”。现代 C++ 不是让这些问题消失，而是尽量让类型和作用域替你表达答案。本章用 spdlog 的对象关系建立一套分析方法。

## 5.1 先画所有权，再看指针语法

典型同步 logger 的对象图：

```text
registry ─shared_ptr─> logger
                         │
                         ├─shared_ptr─> sink A ─unique_ptr─> formatter A
                         └─shared_ptr─> sink B ─unique_ptr─> formatter B
```

含义：

- registry 和使用者都可能持有 logger，因此使用 `shared_ptr`；
- logger 之间可以共享一个 sink，因此 `sink_ptr` 是 `shared_ptr<sink>`；
- 每个 sink 独占自己的 formatter，因此使用 `unique_ptr<formatter>`；
- 类内部的 `vector`、`string`、file helper 等值成员随其宿主一起销毁。

画图时区分三种边：拥有、共享拥有、只借用。普通裸指针/引用并不自动等于危险；危险的是没有写清它借用谁、能借多久。

## 5.2 `unique_ptr`：唯一所有权和显式转移

formatter 接口的 `clone()` 返回 `unique_ptr`：

```cpp
virtual std::unique_ptr<formatter> clone() const = 0;
```

`logger::set_formatter(std::unique_ptr<formatter> f)` 接收所有权，再把克隆体分给各 sink。调用者必须写：

```cpp
logger->set_formatter(std::move(formatter));
```

此后原 `formatter` 变量通常变为 null，不能继续当成原对象使用。这比注释“本函数会接管指针”更可靠：不 `move` 就无法通过编译。

优先用 `std::make_unique<T>(...)`/`std::make_shared<T>(...)`，避免 `new` 与所有权包装分成两个步骤。

## 5.3 `shared_ptr`：对象可以活过某个持有者

队列里的一条异步消息保存 originating logger 的 `shared_ptr`。即使用户在消息处理前丢掉自己的 logger，队列仍能保证后台处理时 logger 存活。

但 `shared_ptr` 的线程安全常被误读：

- 多个不同 `shared_ptr` 实例并发增减同一个控制块是安全的；
- 这不等于被指向对象的任意成员操作自动线程安全；
- sink 是否可并发写仍由 `_mt` 锁或外部同步决定。

共享所有权还可能形成环：A 持有 B、B 持有 A，引用计数永不归零。因此要识别“所有权方向”。

## 5.4 `weak_ptr`：可失效的观察关系

`async_logger` 保存 `weak_ptr<thread_pool>`：

```cpp
if (auto pool = thread_pool_.lock()) {
    pool->post_log(shared_from_this(), msg, overflow_policy_);
} else {
    throw_spdlog_ex("async log: thread pool doesn't exist anymore");
}
```

`lock()` 原子地尝试取得一个临时 `shared_ptr`。成功则在本作用域保持 pool 存活，失败说明它已销毁。

为什么不保存裸指针？裸指针无法检测对象已销毁。为什么不保存 `shared_ptr`？registry 拥有 pool，pool 的队列消息又拥有 logger；若 logger 再强拥有 pool，会让 shutdown 与释放关系更难控制。`weak_ptr` 精确表达“依赖它工作，但不负责让它永生”。

## 5.5 借用 view 的生命周期

同步 `logger::log_()` 中：

```cpp
memory_buf_t buf;
// 写入 buf
log_msg msg(..., string_view_t(buf.data(), buf.size()));
log_it_(msg, ...);
```

可以画时间线：

```text
进入 log_ ── 创建 buf ── 创建借用 buf 的 msg ── sink 全部完成 ── 销毁 msg ── 销毁 buf
                         [       借用有效区间       ]
```

下面这种自定义 sink 是错误的：

```cpp
saved_view_ = msg.payload; // sink_it_ 返回后，底层 buf 很快销毁
```

若要跨调用保存，必须复制到拥有内存的 `std::string` 或项目的 `log_msg_buffer`。看到 `string_view`、引用、iterator、span 时都要问：底层容器若重分配/销毁，它还有效吗？

## 5.6 移动后要修复内部 view

[include/spdlog/details/log_msg_buffer-inl.h](../../include/spdlog/details/log_msg_buffer-inl.h) 是非常好的生命周期教材。它把 logger 名、payload 和源码位置字符串复制进自己的 `buffer`，然后 `update_string_views()` 让基类中的 views 指回新内存。

为什么移动/复制后还要更新？因为 view 内保存的是地址。即使内容已经复制或移动到新 buffer，旧地址也不一定等于新地址。一个类型同时含“拥有的存储”和“指向自身存储的指针/view”时，默认 copy/move 往往不够，必须重建内部关系。

这类类型要重点测试：

- 复制后销毁原对象，新对象仍可用；
- 移动后目标对象 view 正确；
- move assignment 后 view 正确；
- 空字符串和 source location 为空的情况。

## 5.7 锁也是资源：RAII 保证释放

```cpp
std::lock_guard<Mutex> lock(mutex_);
sink_it_(msg);
```

即使 `sink_it_` 抛异常，栈展开也会析构 `lock` 并解锁。C 风格的 `lock(); do_work(); unlock();` 在每个 early return 和错误路径上都要手工配对。

`std::unique_lock` 比 `lock_guard` 更灵活，可配合 `condition_variable::wait` 临时解锁和重新上锁。在线程队列中两者都有使用场景。

## 5.8 异常边界与错误策略

spdlog 定义 `spdlog_ex`，并通过宏兼容“启用异常”与 `SPDLOG_NO_EXCEPTIONS` 两种构建。logger 的 sink 调用在 `SPDLOG_TRY`/`SPDLOG_LOGGER_CATCH` 边界内，默认错误处理会把错误写到 stderr，并限制报错频率；也能设置自定义 handler。

这体现库设计的几个问题：

1. 哪些失败应该反馈给调用者？
2. 日志系统自身失败时，是否允许让业务崩溃？
3. 错误 handler 自身能否再调用同一个日志系统？这可能递归。
4. 构造期打开文件失败和运行期某次写失败，策略是否一样？

不要写空 `catch (...) {}` 吞掉所有信息。至少保留错误上下文和可观察通道；同时避免错误路径无限递归。

## 5.9 析构、flush 与 shutdown

“对象销毁”不总等于“所有数据已落盘”：

- 用户态 buffer 可能尚未 flush；
- 异步消息可能还在队列；
- 进程异常终止不会保证普通析构都运行；
- 多个全局/静态对象的销毁顺序可能复杂。

正常退出前可在明确的应用生命周期边界调用 `spdlog::shutdown()`。但日志不能替代关键数据持久化协议；需要崩溃一致性的业务数据应使用适合的存储与 fsync 策略。

## 5.10 一套通用的生命周期审查表

看到任意成员或参数时逐项问：

1. 它拥有资源，还是借用？
2. 谁创建，谁销毁？
3. 能否为空/失效？如何检测？
4. copy 是深拷贝、共享，还是禁止？
5. move 后源和目标分别满足什么不变量？
6. 是否跨线程？谁同步？
7. 异常/early return 时资源是否释放？
8. 宿主析构时，成员析构的逆序是否正确？

## 5.11 本章练习

- 在纸上画异步 logger、registry、thread pool、队列消息之间的强/弱引用。
- 写一个错误的 `string_view` 保存示例，用 ASan 尝试观察 use-after-scope，然后改成 `std::string`。
- 阅读 `logger::set_formatter()`，说明为什么前 N-1 个 sink clone、最后一个 sink move。
- 阅读 `log_msg_buffer` 的复制/移动实现，为四种场景各写一个测试草案。
- 解释“`shared_ptr` 是线程安全的”这句话怎样说才准确。

下一章：[06 并发与异步日志](06-async.md)。
