# 25：并发正确性——用 happens-before 和不变量证明队列

会用 `mutex` 不等于会写正确的并发程序。本章不按 API 罗列知识，而是选取 spdlog 的 async queue、worker、sink 和 registry，逐条说明：要证明什么、证明依赖哪些前提、反例在哪里。

## 25.1 先把“线程安全”拆成命题

“线程安全”过于模糊，至少要拆成：

- **memory safety**：没有悬空、越界和 data race；
- **invariant preservation**：共享结构始终合法；
- **linearizability**：每次并发操作看起来在调用与返回之间某一瞬间生效；
- **ordering**：需要有序的事件满足指定偏序；
- **liveness**：在写明的调度/资源前提下，操作最终完成；
- **boundedness**：内存、线程、队列等资源有可说明的上界。

一个组件可以满足其中一些而不满足另一些。例如 mutex 能保护内存安全，却不承诺调度公平。

## 25.2 证明共享结构的五步法

```text
1. 列出全部共享状态
2. 写出不变量
3. 给每项状态标注保护机制
4. 找每个操作的 linearization point
5. 检查失败、取消、关闭和重入路径
```

不要从“代码里有锁”倒推正确；先写命题，再检查锁是否足够支持它。

## 25.3 bounded queue 的状态与不变量

以 `details::mpmc_blocking_queue<T>` 为例，可把核心状态抽象为：

```text
Q = circular_q<T>
capacity = max_items
mutex = queue_mutex_
not_empty / not_full = condition variables
```

主要不变量：

```text
0 <= Q.size <= capacity
对 Q 的结构性访问都发生在持有 queue_mutex_ 时
Q 非空才允许 front/pop
非 overwrite 模式下，Q 未满才允许 push
```

`circular_q` 本身不是并发容器；外层 queue 用同一把 mutex 把多步状态转换变成一个临界区。

## 25.4 enqueue 的证明

阻塞 enqueue 可以抽象成：

```text
lock(m)
wait(not_full, predicate: !Q.full)
Q.push_back(item)
unlock(m)
notify(not_empty)
```

### Safety

- predicate 在持锁状态检查，所以检查与 push 之间没有别的线程能填满 Q；
- push 后 size 仍不超过 capacity；
- 所有 producer 修改 Q 都由同一 mutex 排他。

### Linearization point

可以把持锁状态下 `Q.push_back(...)` 成功改变队列的时刻视为该 enqueue 的线性化点。在此之前 item 不属于队列；在此之后 consumer 可观察到它。

### Visibility

producer 在 unlock 前完成 item 写入。consumer 后续 lock 同一 mutex：

```text
producer writes
  sequenced-before unlock(m)
  synchronizes-with later successful lock(m)
  happens-before consumer reads
```

所以可见性不是由 `notify_one()` 单独提供的。

## 25.5 dequeue 的证明

```text
lock(m)
wait(not_empty, predicate: !Q.empty)
move Q.front into local item
Q.pop_front()
unlock(m)
notify(not_full)
return item
```

必须在仍持锁时把元素移到 consumer 私有对象并 pop。否则另一个 consumer 可能改变 front，或 producer overwrite 同一槽位。

线性化点可取 `pop_front()` 改变队列成员关系的时刻。返回值的 move 发生在互斥保护内，返回后的 local item 不再共享队列存储。

## 25.6 为什么 condition variable 必须带 predicate

错误直觉：收到通知就意味着条件成立。

现实中：

- condition variable 允许 spurious wakeup；
- 从唤醒到重新拿到 mutex 之间，别的线程可能再次改变条件；
- 多个等待者可能竞争同一个状态变化。

因此等待的语义是循环检查状态：

```cpp
cv.wait(lock, [&] { return condition; });
```

通知只是“状态也许变了，请重查”，predicate 才是正确性条件。

## 25.7 三种 overflow policy 是三种产品语义

队列满时没有无代价选择：

| 策略 | 状态转换 | 调用者代价 | 信息代价 |
|---|---|---|---|
| block | 等待直到有空位再入队 | 尾延迟、可能连锁阻塞 | 不因队满主动丢弃 |
| overrun_oldest | 删除最老项，插入新项 | 快 | 丢旧消息 |
| discard_new | 保持队列，拒绝新项 | 快 | 丢新消息 |

这不只是 queue 实现参数，而是系统在过载时选择保护“旧事实”“新事实”还是生产者延迟。

`overrun_counter`/`discard_counter` 是诊断证据，不会恢复丢失的数据。计数本身也无法告诉你具体丢了哪条业务事件。

## 25.8 异步消息所有权证明

需要证明 worker 处理消息时所有依赖仍存在。

### 文本

`async_msg` 继承/包含 owning `log_msg_buffer`，把原本借用的文本复制到自己的 buffer，并重新绑定 views。因此：

```text
lifetime(text used by worker) == lifetime(queued async_msg)
```

### logger

queued message 持有 `shared_ptr<async_logger>`。只要消息还在队列或 worker 手中，logger 的引用计数不会归零。

### thread pool

async logger 保存的是 `weak_ptr<thread_pool>`，投递时 lock；这避免 logger 和 pool 形成强引用环。lock 失败表示 pool 已不可用，此路径必须按库的错误契约处理，而不能假装投递成功。

设计结构是：

```text
thread_pool queue ──strong──> async_logger
async_logger      ──weak────> thread_pool
```

## 25.9 sink 的序列化证明

`base_sink<Mutex>::log()` 在持有同一个 `mutex_` 时执行整个 `sink_it_()`。因此同一个 `_mt` sink 实例的格式化状态和输出操作在进程内被串行访问。

证明范围必须写清：

- 保证的是**同一个 sink 对象**内部的互斥；
- 不保证多个不同 sink 对象之间形成事务；
- 不保证另一个进程不会同时写同一文件；
- 不保证 OS/设备已经持久化；
- `_st` 版本使用无操作 mutex，把“不并发调用”作为外部前提。

这是“名字里 mt/st”的真正含义：证明责任放在哪一侧。

## 25.10 FIFO 到底保证哪一段顺序

queue 是 FIFO，意味着在它定义的线性化顺序中先入队的元素先出队。但若有多个 worker：

```text
dequeue A → worker 1 做慢 I/O ─────────→ complete A
dequeue B → worker 2 做快 I/O → complete B
```

dequeue 顺序 A、B 不推出完成顺序 A、B。进一步还要区分：

- 同一 producer 的程序顺序；
- 多 producer 竞争形成的 enqueue 顺序；
- queue dequeue 顺序；
- formatter/sink 开始顺序；
- syscall 返回顺序；
- 设备或远端观察顺序。

任何“日志有序”的承诺都必须指出是哪两个边界之间的顺序。

## 25.11 shutdown 是一个协议，不是析构魔法

thread pool 析构大致执行：

```text
为每个 worker 阻塞投递 terminate
join 所有 worker
```

若建立以下前提，可以推导 drain：

```text
P1: 不再有新 producer 投递
P2: 每个 terminate 排在已有消息之后
P3: worker 最终从 queue 取消息并处理
P4: sink 操作最终返回
```

则每个 worker 在看到 terminate 前会消费排在它前面的工作，join 最终返回。

去掉任一前提就不能照搬结论：

- producer 仍投递：消息可能排到 terminate 之后，甚至访问正在销毁的 pool；
- sink 永久阻塞：worker 无法到 terminate；
- worker 数量和终止消息协议不匹配：可能有线程无法退出。

所以关闭的本质是**先关闭输入，再排空，再停止执行者，最后释放资源**：

```text
stop accepting → drain → terminate workers → join → destroy
```

## 25.12 registry：锁、裸指针与重入

registry 用 mutex 保护 logger map 等共享状态，但仍有需要调用者理解的边界。

### cached raw default logger

`get_default_raw()` 走无锁 raw pointer 快路径，因此库的接口契约明确要求它不能与替换 default logger 的操作并发。省掉锁/引用计数的成本，代价是调用者承担生命周期与并发证明。

### 在锁内调用外部 callback

`apply_all` 在持有 registry mutex 时调用传入函数。若 callback 再进入需要同一把非递归 mutex 的 registry 操作，就可能自锁死锁。

这揭示一条通用设计规则：

> 在内部锁下调用用户代码，会把锁顺序、阻塞时间、异常与重入风险暴露给未知代码。

若某接口确实这样设计，文档和调用方都必须把“callback 不重入/不长时间阻塞”视为重要前提。

## 25.13 formatter 配置为什么未必是事务

logger 给多个 sinks 设置 formatter 时，需要为每个 sink clone 一份带独立可变状态的 formatter。更新过程逐 sink 执行。

假如中途 clone 或配置抛异常，前面的 sink 可能已经更新，后面的尚未更新。除非实现显式地“先全部构造成功，再统一提交”，否则不能声称 strong exception guarantee 或全有全无配置。

通用审查方法：

```text
prepare 是否可能失败？
第一次可见修改在哪里？
失败后能 rollback 吗？
多个对象的更新是否有共同 commit point？
```

单对象加锁不等于跨对象事务。

## 25.14 Deadlock 的本质是等待环

经典必要条件可以记成：互斥、持有并等待、不可抢占、循环等待。工程上最有效的约束是全局锁顺序：

```text
总是先 lock registry，再 lock sink
```

但 callback/reentrancy 会悄悄加入未知的锁边。检查一段代码不能只数 mutex，需画 wait-for graph：

```text
thread A holds L1 → waits L2
thread B holds L2 → waits L1
```

避免方案包括缩小锁范围、锁外调用 callback、复制快照后遍历、统一锁顺序；每种方案都改变一致性或复制成本，需要结合契约选择。

## 25.15 Liveness 不能只靠源码证明

C++ mutex 通常不承诺严格公平。即使没有死锁，一个线程也可能饥饿；即使 queue 有消息，worker 也可能因调度、I/O、资源故障长时间不能前进。

因此 liveness 结论总带环境假设：

```text
线程最终获得调度
锁持有者最终释放锁
I/O 最终返回
没有无限 producer 让 drain 永无结束
```

生产系统要用 timeout、watchdog、queue depth、处理延迟和丢弃计数观测这些假设是否在现实中成立。

## 25.16 如何测试并发命题

普通单元测试只能覆盖少量调度。组合证据更可靠：

1. **不变量测试**：高并发 push/pop 后数量守恒；
2. **边界测试**：容量 1、满队列、空队列、立即 shutdown；
3. **故障注入**：sink 变慢、抛异常、磁盘满；
4. **重复/随机调度**：大量短测试循环；
5. **ThreadSanitizer**：寻找 data race；
6. **指标**：真实环境的 queue depth、blocked time、drop count。

测试“最终有 N 条”还不够。根据契约分别检查丢失、重复、局部顺序、阻塞上界和退出性。

## 25.17 一张证明记录表

阅读任意并发类时建立下表：

| 命题 | 依赖机制 | 前提 | 反例/未保证 | 证据 |
|---|---|---|---|---|
| queue 不越界 | mutex + predicate | 所有访问走接口 | 绕过锁直接访问 | code review + test |
| message 可见 | unlock/lock HB | 同一 mutex | 只 notify 不锁 | language rule + TSan |
| worker 可安全读文本 | owning copy | copy 成功 | 保存 caller view | ASan test |
| shutdown 返回 | terminate + join | sink 最终返回 | 永久阻塞 I/O | timeout/fault injection |

这张表比“加锁了，所以线程安全”更接近工程证明。

## 25.18 本章检验

1. queue 的 linearization point 和数据可见性分别由什么提供？
2. 为什么 condition variable 的通知不是事实本身？
3. FIFO queue 为什么不能推出多 worker 完成顺序？
4. thread pool 析构要保证 drain，需要哪些外部前提？
5. registry raw pointer 快路径把哪项证明责任交给了调用者？
6. 为什么每个 sink 都有 mutex，仍不能获得多 sink 原子提交？

下一章向下穿过标准库和系统调用：[26 内核 I/O 与持久化边界](26-kernel-io-reliability.md)。
