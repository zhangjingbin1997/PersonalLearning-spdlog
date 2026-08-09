# 29：源码证明式走读——从代码到保证，而不是从名字到猜测

这一章训练一种比“顺着函数读完”更重要的能力：从源码中提出命题，列出前提，找到建立保证的语句，再主动构造反例限制结论。

源码行号会随版本变化，所以以下以“文件 + 函数”为主要定位。入口文件都可直接打开：

- [`logger.h`](../../include/spdlog/logger.h) 与 [`logger-inl.h`](../../include/spdlog/logger-inl.h)
- [`async_logger-inl.h`](../../include/spdlog/async_logger-inl.h)
- [`log_msg_buffer-inl.h`](../../include/spdlog/details/log_msg_buffer-inl.h)
- [`mpmc_blocking_q.h`](../../include/spdlog/details/mpmc_blocking_q.h)
- [`thread_pool-inl.h`](../../include/spdlog/details/thread_pool-inl.h)
- [`base_sink-inl.h`](../../include/spdlog/sinks/base_sink-inl.h)
- [`pattern_formatter-inl.h`](../../include/spdlog/pattern_formatter-inl.h)
- [`file_helper-inl.h`](../../include/spdlog/details/file_helper-inl.h)
- [`rotating_file_sink-inl.h`](../../include/spdlog/sinks/rotating_file_sink-inl.h)
- [`registry-inl.h`](../../include/spdlog/details/registry-inl.h)

## 29.1 证明模板

每次走读都填六栏：

```text
Claim:          想证明的准确命题
Preconditions:  命题成立需要什么
Code path:      哪些状态转换建立了它
Linearization/lifetime boundary: 生效点或生命区间
Counterexample: 哪种输入/调度/故障使更强说法不成立
Evidence:       测试、sanitizer、trace、benchmark 怎样支持
```

请刻意避免“显然”“应该”“大概”。如果无法写出前提，结论多半过强。

## 29.2 证明一：runtime level 在格式化前早退

### Claim

若 logger level 拒绝消息，且 backtrace 未启用，`logger::log_()` 不创建格式 buffer，也不调用 fmt 和 sinks。

### Code path

在 `logger.h` 的 protected template `log_()` 中：

```text
should_log(lvl)
tracer_.enabled()
both false → return
之后才构造 memory_buf_t 并 vformat_to
```

### 不能扩大成什么

不能说“被 runtime level 过滤的日志绝对零成本”或“参数不会求值”。C++ 在进入 `log(...)` 前已对调用参数求值：

```cpp
logger->debug("value={}", expensive());
```

`expensive()` 是否执行取决于调用表达式/宏是否在编译期删除，而不是 `log_()` 内部早退。

### Evidence

写一个递增 counter 的参数函数，分别测试普通 `logger->debug(...)` 与 compile-time disabled 宏。再用 benchmark 分开测：

```text
argument construction
level check
formatting
sink I/O
```

不要用一个总时间猜每层成本。

## 29.3 证明二：同步路径中的 borrowed payload 有效

### Claim

对普通同步 logger，`log_()` 构造的 `log_msg.payload` 可以借用局部 `memory_buf_t`，因为 sinks 在 buffer 析构前完成消费。

### Preconditions

- 实际调用的是同步 `logger::sink_it_()`；
- sink 不把传入 view 保存到调用返回之后；
- formatter/output 在同步调用栈中完成。

### Lifetime proof

`logger.h::log_()` 中的词法/动态区间：

```text
t0 construct buf
t1 format bytes into buf
t2 construct log_msg(view(buf))
t3 log_it_
   └─ sink_it_
      └─ sink->log(msg) returns
t4 leave try block; destroy log_msg and buf
```

所有 payload use 发生在 `[t2, t3-return]`，owner lifetime 是 `[t0, t4]`，前者被后者包含。

### Counterexample

自定义 sink 若把 `msg.payload.data()` 存进成员，稍后再读，就破坏 sink 接口的借用契约。同步 logger 自己正确并不能保护恶意/错误扩展。

### Evidence

实现一个错误 sink 保存 raw view，调用后制造 stack/heap churn，再用 ASan 运行。修正版 sink 应复制成自己的 `std::string`。

## 29.4 证明三：异步路径建立 owning value

### Claim

async message 的 logger name、payload 和 source strings 不依赖 caller 原始字符存储的生命周期。

### Code path

1. `async_logger::sink_it_()` lock weak thread pool；
2. `thread_pool::post_log()` 构造 `async_msg`；
3. `async_msg` 构造其 `log_msg_buffer` 基类；
4. `log_msg_buffer` 把 name、payload、source 字符复制进自己的 `buffer`；
5. `update_string_views()` 把 views/指针重新指向该 buffer；
6. owning `async_msg` 被 move 入 queue。

### 为什么 move 后还要更新 view

`log_msg` 基类里的 views 保存地址与长度。move `buffer` 后，即便字符存储经常被容器转移，不能让旧 view 继续被默认视为指向新对象。move constructor/assignment 显式 `update_string_views()`，重新建立不变量：

```text
logger_name.data and payload.data point inside this->buffer
source strings, when present, point inside this->buffer
```

### Counterexample

只复制 `log_msg` 会复制 view 数值，不会复制其指向的字符。caller buffer 销毁后仍悬空。“对象已经 copy 了”不等于“传递闭包中的全部数据都 owned”。

### Evidence

用临时 `std::string` 和动态 source 信息投递，阻塞 worker 让 caller 先返回，然后检查 sink 输出；结合 ASan。还应单测 copy/move 后每个 view 的范围均落在目标 buffer 内。

## 29.5 证明四：同一个 `_mt` sink 实例内串行

### Claim

通过 `base_sink<Mutex>` public `log/flush/set_pattern/set_formatter` 调用访问同一 sink 实例时，真实 mutex 版本将这些操作互斥。

### Code path

`base_sink-inl.h` 中每个 public operation 先构造 `lock_guard<Mutex>`，再调用 protected `sink_it_`、`flush_` 或 formatter 更新。锁的 scope 包含 pattern formatting 与具体 I/O。

### Invariant

```text
at most one thread executes protected mutable sink operation
for this sink instance through these entry points
```

### Counterexamples / limits

- `_st` 的 Mutex 是 no-op，需要外部串行；
- 两个 sink 对象有两把锁，不互斥；
- 外部进程不共享这把 C++ mutex；
- 派生类若绕过基类入口暴露未加锁状态，证明不覆盖它；
- 串行不等于公平，也不等于设备持久化。

### Evidence

自定义 test sink 在 `sink_it_()` 中对 `active_calls` 加一并记录最大值，多线程压测 `_mt` 应观察到 1。对 `_st` 的并发压测本身违反契约，不能拿结果当库 bug。

## 29.6 证明五：bounded queue 的状态可线性化

### Claim

在非 MinGW 主路径中，blocking enqueue 与 dequeue 对 circular queue 的结构修改由同一 mutex 串行，并可分别以 `push_back`/`pop_front` 为线性化点。

### Code path

`mpmc_blocking_q.h`：

```text
enqueue: lock → wait(!full) → push_back → unlock → notify consumer
dequeue: lock → wait(!empty) → move front → pop_front → unlock → notify producer
```

MinGW 分支把 notify 放在释放 mutex 前，但核心不变量仍由同一 mutex 与 predicate 维护。

### Safety proof

- wait 返回时持锁且 predicate 为真；
- predicate 到结构修改之间无人能修改 Q；
- `push_back`/`pop_front` 后 circular queue 自身不变量成立；
- unlock/lock 为 item 内容建立 happens-before。

### Counterexamples / limits

- queue FIFO 不承诺不同 producer 的墙钟先后；竞争 enqueue 的线性化顺序才是 queue 顺序；
- condition variable 不承诺严格公平；
- blocking enqueue 可能无限等待，若 consumer 永不前进；
- `enqueue_nowait` 满时按 circular queue 语义覆盖最旧项，不保持“不丢”命题。

### Evidence

容量 1 是最有价值的边界：多 producer/consumer 循环发送带唯一 ID 的消息，分别检查 block、overrun-oldest、discard-new 的计数与结果集合。

## 29.7 证明六：async logger 与 thread pool 不形成强引用环

### Claim

async logger 对 pool 使用 weak ownership，而 queued work 对 logger 使用 strong ownership，所以消息处理期间 logger 可存活，同时 logger 本身不会永久阻止 pool 释放。

### Object graph

```text
registry/user ──shared_ptr──> async_logger
async_logger  ──weak_ptr────> thread_pool
thread_pool.queue.async_msg ──shared_ptr──> async_logger
```

投递时 `async_logger::sink_it_()` 执行 weak `lock()`。成功则获得临时 strong pool pointer；失败则走错误处理，不能解引用已销毁 pool。

### Counterexamples / limits

- 这只解决引用环和单次 lock 的 pool lifetime，不让“销毁期间继续生产”变合法；
- 用户在 callback/sink 中另建 shared_ptr 环，库无法自动打破；
- `shared_ptr` 只保证对象生命周期，不保证对象内部操作线程安全。

### Evidence

用 `weak_ptr<logger>` 观察 drop + drain 前后 expired 状态，确认 queued message 会临时延长 logger 生命周期，处理完后能够释放。

## 29.8 证明七：thread pool shutdown 只在明确前提下 drain

### Claim

若停止并发投递、queue 保持 FIFO、每个 worker/sink 最终前进，thread pool 析构插入每 worker 一个 terminate 并 join，可等待析构开始前已排队工作完成。

### Code path

`thread_pool-inl.h::~thread_pool()`：

```text
for each worker: blocking enqueue terminate
for each worker: join
```

worker `process_next_msg_()` dequeue 一项：log 调 backend、flush 调 backend flush、terminate 返回 false 结束循环。

### Proof sketch

1. 无新 producer，所以终止标记之后不会产生未受协议约束的新工作；
2. terminate 在已有 queue items 之后线性化；
3. FIFO 保证 worker 先 dequeue 这些 items；
4. 已 dequeue 的工作由相应 worker 完成后才继续其循环；
5. 每个 terminate 只会使消费它的 worker 退出；数量等于 worker 数；
6. sink 最终返回且线程最终调度，所以所有 join 最终返回。

### Counterexamples

- producer 与析构并发：可能把日志放到 terminate 之间/之后，或访问被销毁对象；
- sink 永久阻塞：join 永不返回；
- 进程被 kill/power loss：析构协议根本没有机会完成。

### Evidence

测试先 gate 住 sink，使多条消息积压；停止 producers 后启动 shutdown；解除 gate，确认全部预期消息出现且析构返回。另做 timeout 故障测试展示 blocked sink 的 liveness 边界。

## 29.9 证明八：multi-sink fan-out 不是 atomic

### Claim

logger 对多个 sinks 的 delivery 可部分成功。

### Code path

`logger-inl.h::sink_it_()` 顺序遍历 `sinks_`：对每个 sink 单独 `should_log`，然后在各自的 try/catch 宏范围调用 `sink->log(msg)`。

### Counterexample trace

```text
sink[0].should_log = true
sink[0].log = success, externally visible bytes written
sink[1].should_log = true
sink[1].log = throws
error handler runs
```

没有 rollback sink[0] 的代码，也没有跨 sink prepare/commit。更简单地，两个 sink levels 不同就足以让 delivery sets 不同，这甚至不是故障。

### Evidence

组合 memory sink A 和 throwing sink B，断言 A 已有记录且 error handler 被调用。交换 sink 顺序，再观察库错误策略对后续 sink 是否继续的实际效果；不要脱离当前异常宏配置猜测。

## 29.10 证明九：formatter 被预编译，并在 sink 锁内使用

### Claim

pattern 在配置路径被解析成 `formatters_` 操作序列；热路径遍历该序列。对 `base_sink` 的常规 `_mt` 调用，formatter 的 mutable time cache 位于同一 sink mutex 保护内。

### Code path

`pattern_formatter` constructor / `set_pattern()` 调 `compile_pattern_()`：

```text
pattern chars → literal formatter / flag formatter objects
```

`format()`：必要时按秒更新 `cached_tm_`/`last_log_secs_`，再遍历 `formatters_` 写入 destination。

`logger::set_formatter()` 为多个 sinks clone formatter，使每个 sink 获得独立 `unique_ptr` 状态；最后一个 sink 可直接 move 原对象。

### Counterexamples / limits

- 直接在没有外部同步的上下文共享并调用一个可变 formatter 对象，不能借用 sink 的锁证明；
- formatter cache 优化的是时间转换等稳定工作，不意味着整条格式化零成本；
- 给多个 sinks 设置 formatter 的更新是逐项执行，不自动具备跨 sinks strong transaction guarantee。

### Evidence

benchmark 固定 pattern 的重复日志；再频繁调用 set_pattern 对比配置成本。自定义 stateful flag formatter 用 clone 记录独立实例地址，验证 sinks 不共享同一个可变 handler。

## 29.11 证明十：formatter 配置可能部分更新

### Claim

若为多个 sinks 设置 formatter 时中间的 clone/set 操作抛出，已有 sink 可能已更新，而后续 sink 尚未更新。

### Code path

`logger-inl.h::set_formatter()` 在循环中立即执行：

```text
sink0.set_formatter(f.clone())  // visible mutation
sink1.set_formatter(f.clone())  // may throw
...
last.set_formatter(move(f))
```

它没有先创建全部 clones 的 prepare vector，也没有 rollback 已提交 sinks。

### 这不是在说什么

这不表示正常 formatter 必然抛出，也不自动构成使用问题；它只是限定异常保证：不能从 `unique_ptr` 或每 sink 锁推导“所有 sinks 全有全无地改变”。

### Evidence

实现第 N 次 `clone()` 抛异常的 test formatter，给三个 test sinks 配置；捕获异常后检查每个 sink 的 formatter identity/output。

## 29.12 证明十一：rotation size 是 cache，rotation 不是 crash transaction

### Claim

rotating sink 用 `current_size_ + formatted.size()` 预测边界，仅临界时 flush 并查询实际 file size；rotation 是多次外部状态转换。

### Code path

`rotating_file_sink-inl.h::sink_it_()`：

```text
format
new_size = cached current_size + formatted.size
if over threshold:
    flush
    if real file size > 0: rotate
write
cached current_size = new_size
```

`rotate_()`：close，倒序对代际文件 remove/rename，最后 reopen/truncate active。

### Counterexamples / limits

- 另一个主体修改文件会让 cache 暂时失真；
- 写入或 rename 中途失败时，多文件集合可能处于部分转换状态；
- crash 可能发生在任意系统调用之间；
- 普通 flush 不等同于整个目录命名状态 durable。

### Evidence

用很小阈值验证正常代际顺序；再在自定义文件系统层/测试 double 的第 N 个 rename 注入失败，记录可恢复状态。真实 crash-consistency 需在目标文件系统上以子进程 kill 和目录检查验证。

## 29.13 证明十二：file sink flush 与 sync 是两个函数

### Claim

普通 `file_helper::flush()` 使用 `std::fflush`；更强的 `file_helper::sync()` 另行调用 `os::fsync`。不能把调用前者的 sink `flush()` 描述为后者。

### Code path

在 `file_helper-inl.h` 中直接对照两个函数；再从具体 sink 的 `flush_()` 追到 `file_helper_.flush()`。

### Counterexamples / limits

- 即使显式调用 fsync，保证仍受平台、文件系统与设备契约限制；
- sync 一个文件不自动同步所有相关目录变化；
- syscall 成功不构成多文件 transaction。

### Evidence

用 syscall tracer 对一个 `logger->flush()` 运行轨迹计数，观察实际出现的是 stdio 导致的 write 还是 fsync。运行证据要与源码/平台规范一起解释。

## 29.14 证明十三：default raw pointer 是显式性能契约

### Claim

`registry::get_default_raw()` 返回 `default_logger_.get()`，本身不获取 registry mutex，也不增加引用计数；源码注释明确禁止与 `set_default_logger()` 并发。

### 获得了什么

默认日志 API 的热路径减少 lock 和 shared reference-count 操作。

### 付出了什么

调用者/程序架构必须保证：使用 raw pointer 的时间窗内 default owner 不被并发替换/销毁。否则 raw pointer 的 lifetime 与读取本身都不具备所需同步。

### Evidence

源码契约已经是首要证据。可以 benchmark shared lookup 与 raw fast path 的成本，但不要故意运行 data race 后依据“没有崩”判断安全；用 TSan 更可能暴露违规。

## 29.15 证明十四：锁内 callback 引入重入约束

### Claim

`registry::apply_all()` 持有 `logger_map_mutex_` 遍历并调用用户函数。若 callback 同步重入需要同一非递归 mutex 的 registry 操作，可能自死锁。

### Wait-for trace

```text
thread T owns logger_map_mutex_
  → apply callback
     → callback calls registry operation
        → T waits logger_map_mutex_ that T already owns
```

### 为什么库可能这样做

锁内 callback 可以防止 map 在遍历时变化，并让遍历看到一个受保护状态。复制快照后锁外调用能减少重入风险，但会改变对象集合一致性、复制 shared_ptr，并允许 callback 期间 registry 变化。

架构选择有 tradeoff；使用者需要遵守实际接口约束。

### Evidence

用超时测试运行一个 callback，它再次调用 `drop`/注册相关操作，展示等待环。此测试应放独立进程，避免单元测试主进程永久挂住。

## 29.16 证明十五：CMake target 是属性闭包

### Claim

当消费者链接项目导出的 target 时，CMake 会按 PUBLIC/INTERFACE 关系传播所声明的 include directories、compile features/definitions 与 transitive link requirements；这比手工拼 flags 更接近库的真实使用契约。

### Code path

从顶层 [`CMakeLists.txt`](../../CMakeLists.txt) 查找：

```text
add_library / alias targets
target_include_directories
target_compile_definitions / target_compile_features
target_link_libraries
install(EXPORT) / package config
```

再在生成的 build system 中观察消费者 compile/link command。

### Counterexamples / limits

- target 只传播作者声明的属性，漏声明仍会出错；
- PRIVATE 属性不会传给消费者；
- 直接写绝对路径绕过 package target 会丢失属性；
- ABI 兼容仍依赖工具链、runtime 和配置匹配。

### Evidence

建一个最小外部 consumer，分别链接 package target 与手工 library path，用 verbose build 对比命令行，并运行安装后的 `find_package` 测试。

## 29.17 从“读懂”升级到“能证伪”

真正掌握一个组件的标志不是能复述正常流程，而是能回答：

```text
最强可证明结论是什么？
它的最小前提集合是什么？
删掉哪个前提会得到最短反例？
哪个测试只展示样例，哪个工具能发现一类违规？
哪项保证停在 library，哪项必须由 OS/应用/部署补足？
```

你可以把这五问用于任何 C++ 项目：容器、线程池、RPC、数据库 client、缓存和插件系统。

## 29.18 本章任务

不要立刻看答案，任选三项完成一页证明记录：

1. backtracer 的容量和 owning/lifetime 不变量；
2. error handler 的限频与重入边界；
3. periodic worker 的停止协议；
4. daily sink 计算下一次 rotation 的时间假设；
5. `logger` copy/clone 后哪些状态共享、哪些状态复制；
6. header-only 与 compiled target 如何避免/触发 ODR 风险；
7. `circular_q` overwrite 时 head/tail/counter 的不变量；
8. 多 worker async flush 的具体 ordering 范围。

建议产物格式：

```text
命题：
源码路径：
前提：
不变量/同步边：
失败点：
明确未保证：
最小反例：
验证命令：
观察结果：
结论是否需要收窄：
```

最后进入高强度练习：[30 本质层实验册](30-deep-workbook.md)。
