# 19：数据结构与算法——从“不变量和复杂度”读成熟源码

日志库不是算法竞赛项目，但充满工程化数据结构：vector、hash map、环形队列、解析器、文件轮转。学习重点是选择依据、不变量、复杂度、内存布局和边界测试。

## 19.1 先建立成本模型

Big-O 描述输入规模增长趋势，不直接给出真实纳秒数。工程选择同时考虑：

- N 的实际范围；
- 常数因子和 cache locality；
- 分配次数；
- 最坏情况是否可接受；
- 并发同步；
- 异常/失败路径；
- 代码复杂度。

logger 通常只有少量 sinks，`vector` 的 O(N) 遍历比建立复杂索引更合适。registry 按名字频繁查找，用 hash map 比每次线性扫 logger vector 更自然。

## 19.2 `vector<shared_ptr<sink>>` 的选择

优点：

- 元素连续，遍历局部性好；
- 末尾添加摊销 O(1)；
- sink 顺序就是分发顺序；
- shared_ptr 类型统一，实际对象可多态。

代价：

- 中间插删 O(N)；
- 扩容使元素引用/iterator 失效；
- 每个 shared_ptr 有控制块/引用计数成本；
- 遍历中的虚调用与具体 sink I/O 相比通常很小，但仍存在。

不要只因 list 中间插入 O(1) 就换链表：寻找插入位置仍可能 O(N)，节点分配和 cache locality 也更差。

## 19.3 registry 的 hash map

```cpp
std::unordered_map<std::string, std::shared_ptr<logger>> loggers_;
```

预期查找/插入 O(1)，最坏可退化。字符串 hash 与 key 分配有成本，但 logger 创建/查询通常不是每条日志最内层的主要路径；默认 API 还缓存 raw default logger 加速。

不变量：

- 名字唯一，除非显式 replace；
- map 中的 shared_ptr 非空；
- default logger 若非空，应与注册/替换语义一致；
- 所有 map 和相关全局状态操作遵守 mutex 约束。

`throw_if_exists_()` 与插入必须在同一临界区，否则 check-then-act 会竞争。

## 19.4 raw default pointer 是空间换时间的 cache

registry 同时维护 `shared_ptr<logger> default_logger_`，并提供 raw pointer 快速读取。raw pointer 不增加引用计数，减少每条全局 API 调用成本，但带来明确限制：不能一边有线程调用默认 API，一边替换 default logger。

这是典型 cache 分析：

- source of truth 是哪个？
- cache 何时更新/失效？
- 并发读取怎样安全？
- 加速了多热的路径？
- API 是否清楚暴露限制？

任何 duplicated state 都要维护一致性证明。

## 19.5 环形队列的表示

`circular_q<T>` 用 vector + head + tail。分配 `capacity + 1` 个槽，保留一个空槽：

```text
empty: head == tail
full:  next(tail) == head
size:  根据 tail/head 相对位置计算
```

若容量为 4，内部槽为 5：

```text
index: 0 1 2 3 4
       [ ][ ][ ][ ][ ]
        H/T             空
```

这种表示用一个额外槽换取 empty/full 判断简单。如果不保留槽，就需额外 size/full bit 区分 `head == tail` 的两种状态。

## 19.6 回绕与模运算

```cpp
tail_ = (tail_ + 1) % max_items_;
```

尾部到 vector 末端后回到 0。逻辑第 i 个元素位于：

```cpp
v_[(head_ + i) % max_items_]
```

环形结构让 push/pop 不移动其余元素，操作 O(1)。但取模成本、分支和对象 move assignment 仍是实际成本。只有 profile 证明需要时，且容量为 2 的幂，才考虑 bit mask 等优化；那会引入容量限制和更多不变量。

## 19.7 覆盖最老元素

队列满后 push：

1. move 新 item 到 tail；
2. tail 前进；
3. 若 tail 追上 head，head 也前进；
4. overrun counter 增加。

例如容量 4，已有 `[0,1,2,3]`，再 push 4 后逻辑内容 `[1,2,3,4]`。被覆盖对象通过 move assignment 接收新值，旧资源由该赋值实现正确释放。

测试不要只断言 size 仍为 4，还应断言顺序和 overrun counter。

## 19.8 为什么 move 后重置源队列

`circular_q` 的 move 不能完全默认，因为除了 vector，head/tail/capacity 也是状态。目标取得所有状态后，源被重置为 disabled empty queue。

这给 moved-from object 一个简单不变量：可析构、empty、push 无效果。标准只要求有效但未指定状态；项目选择更具体状态，就应测试并保持。

自定义 move assignment 还要考虑 self-move。虽然自我 move 很少是业务意图，类型应至少不产生资源破坏/UB；检查实现是否需要 `if (this != &other)`，并由测试决定契约。

## 19.9 blocking queue 是组合而非继承

`mpmc_blocking_queue<T>` 组合 `circular_q<T>`，再增加 mutex、condition variables 和 counters：

```text
circular_q：单线程容器语义
mpmc wrapper：同步与等待语义
thread_pool：任务处理语义
```

分层让 circular queue 可独立测试，不把线程同步混进索引算法。组合还允许 wrapper 控制全部访问，而不是暴露基类操作绕过锁。

## 19.10 pattern formatter 是“先编译，再解释执行”

设置 pattern 时，`compile_pattern_()` 扫描字符串，把它转成：

```text
"[%l] %v"
  → aggregate_text("[")
  → level_formatter
  → aggregate_text("] ")
  → message_formatter
```

结果存为 `vector<unique_ptr<flag_formatter>>`。每条日志只遍历已编译 formatter objects，不必每次重新解析 `%`、padding 和 flag。

这是常见优化模式：配置低频发生，执行高频发生，把解析工作前移并缓存计划。

## 19.11 parser 状态与边界

pattern parser 需要处理：

- 普通字符聚合；
- `%` 引导 flag；
- `%%` 转义百分号；
- 左/右/中 padding；
- truncate 标记；
- 未知 flag；
- pattern 末尾单独 `%`；
- custom flag 优先级；
- flag 是否需要 localtime。

读 `compile_pattern_()` 时画一个小状态机：TEXT → PERCENT → PADDING → FLAG → TEXT。源码未必写成 enum state machine，但你的推理可以这样组织。

测试采用等价类与边界值：空 pattern、全普通字符、每种 flag、宽度 0/1/最大合理值、未知字符、连续 `%`、Unicode/非 ASCII 字节等。

## 19.12 多态指令序列的取舍

每个 compiled flag 是一个 virtual formatter object：

- 优点：扩展 custom flag 简单；每种 flag 逻辑独立；
- 代价：多次 heap allocation、unique_ptr 间接访问和 virtual calls；
- 缓解：pattern 只编译一次；每条消息通常 flag 数量有限；I/O/时间转换可能更贵。

其他设计可以用 variant/opcode 数组减少分配，但扩展性与代码复杂度不同。没有 benchmark 不要断言哪种更好。

## 19.13 时间 cache 是 memoization

pattern formatter 缓存上一次秒值与 `std::tm`。同一秒内许多日志复用日历分解，避免重复 `localtime_r`。

Memoization 正确条件：cache key 必须包含影响结果的所有输入。这里要考虑 time type（local/UTC）属于 formatter 固定配置，timestamp 秒是动态 key。时区在运行时改变是否需要失效，是更隐蔽的外部状态问题。

## 19.14 rotating file 的倒序循环

文件：

```text
log      → log.1
log.1    → log.2
log.2    → log.3
```

必须从最大序号倒序处理。如果从 0 正序：先把 log 改为 log.1，再处理 log.1 时会把刚移动的新文件继续改名，覆盖历史语义。

倒序移动是很多 in-place shift 算法的共同点。类似地，数组右移应从右向左，左移从左向右，以避免覆盖尚未读取的数据。

## 19.15 当前大小是派生 cache

rotating sink 保存 `current_size_`，避免每条日志都做相对昂贵的文件 size 查询。它按 formatted size 累加，但外部修改、磁盘错误或手工 rotate 可能让 cache 失真。

源码在超过门槛时才 flush 并读取真实 size，最近提交也修复了 rotate 后 stale size。测试应覆盖：

- 构造时已有文件；
- 正好等于/刚超过 max；
- 手工 rotate 后 size；
- 写失败/磁盘满；
- 外部 truncate；
- max_files 为 0 等边界。

cache 优化必须列出失效事件。

## 19.16 复杂度表

| 操作 | 预期复杂度 | 重要隐藏成本 |
|---|---|---|
| logger 遍历 sinks | O(S) | virtual call、各 sink I/O |
| registry 按名查找 | 平均 O(1) | string hash、mutex、最坏退化 |
| circular push/pop | O(1) | move assignment、mutex（wrapper） |
| pattern compile | O(P) | 每个 flag 分配对象 |
| pattern format | O(F + output) | time conversion、virtual calls |
| rotate N 个文件 | O(N) system calls | 文件系统、权限、重试等待 |
| backtrace push | O(M)，M 为需拥有的消息字节 | ring index O(1)、message copy、mutex |

S、P、F、N 的实际上限比符号本身更重要。

## 19.17 从不变量生成测试

对 circular queue：

```text
操作序列任意前缀：0 <= size <= capacity
at(i) 对 0 <= i < size 映射到正确逻辑顺序
满时 push 后 size 不变且 oldest 消失
move 后目标顺序保持，源符合 moved-from 契约
```

可以手写随机操作模型测试：用 `std::deque` 做简单 reference model，对同一 push/pop 序列比较结果。这是 property-based testing 的入门形式。

## 19.18 本章项目

### 项目一：画队列状态表

容量设 3，从空开始依次 push 0、1、2、3，pop 两次，再 push 4、5。每一步写 head、tail、size、full/empty、逻辑内容和 overrun。

### 项目二：写 reference model test

生成固定 seed 的 10,000 次 push/pop；空时不 pop。满时让 deque pop_front 再 push_back，对比 circular_q 的 size/front/at/counter。失败时打印 seed 与最短操作前缀。

### 项目三：扩展 custom flag

添加一个输出固定教学标记的 `custom_flag_formatter`，测试 clone、padding、多 sinks 独立实例。解释 compile time 与 per-message time 各做什么。

### 项目四：轮转故障表

不修改生产文件系统，使用临时目录和可控 helper/permission 场景，列出每个 rename 失败点的可观察状态和期望错误。

## 19.19 本章掌握检查

- [ ] 能同时用 Big-O、cache、分配和并发评价容器选择。
- [ ] 能写出 registry、circular queue 的不变量。
- [ ] 能手算环形队列回绕与覆盖。
- [ ] 能解释 pattern 为什么在 set 时 compile。
- [ ] 能从 parser 状态生成边界测试。
- [ ] 能解释轮转必须倒序。
- [ ] 能为任何 cache 列出 source of truth 与 invalidation events。

下一章：[20 性能工程](20-performance-engineering.md)。
