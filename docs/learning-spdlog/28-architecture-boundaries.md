# 28：架构的本质——边界、依赖与变化成本

架构不是目录多、类多或用了多少设计模式。架构是在限制依赖：当需求、平台、性能目标或故障发生变化时，哪些部分必须一起改变，哪些部分可以保持不动。

spdlog 很适合研究这个问题，因为它把一条短短的 `info()` 调用分成 logger、message、formatter、sink、thread pool、registry 和 build target 等不同边界。

## 28.1 复杂性的来源是关系

一百个互不依赖的小函数可能很简单；十个彼此隐式共享状态的类可能极难维护。

可以粗略把工程复杂性理解为：

```text
complexity ≈ states × interactions × failure modes × change frequency
```

架构工作的目标不是消灭复杂性，而是：

- 把不可避免的复杂性放到清晰模块；
- 减少跨边界需要同时成立的假设；
- 让高频变化不扩散；
- 让关键保证能局部证明。

## 28.2 模块边界由不变量定义

“一个类就是一个模块”并不准确。更深的判断是：谁维护哪组不变量？

```text
logger        维护 level/filter/fan-out 策略
formatter     维护 pattern 解释与格式化状态
sink          维护单一输出目标的同步与 I/O 状态
thread_pool   维护 bounded queue 与 worker 生命周期
registry      维护 name → logger 和全局默认对象
CMake target 维护消费该库所需的构建属性集合
```

如果两个类必须知道彼此内部状态才能保持正确，它们实际上没有形成有效边界，只是把一个模块拆成了两个文件。

## 28.3 Information hiding 隐藏的是设计决策

信息隐藏不只是把成员设成 `private`。应隐藏“未来可能改变、且调用方不该依赖”的决策：

- queue 使用 circular buffer 还是别的容器；
- formatter 怎样缓存时间；
- file sink 用 stdio 还是其他 API；
- library 是 header-only 还是 compiled target。

但不能隐藏调用者作正确决策必需的契约，例如：

- async queue 是 bounded；
- overload 时 block 还是 drop；
- view 是否会被保存；
- flush 的保证边界；
- `_st` 需要外部串行。

好的封装隐藏机制，暴露语义。

## 28.4 Mechanism 与 policy 分离

**机制**回答“能怎样做”，**策略**回答“选择哪一种”：

| 机制 | 策略 |
|---|---|
| level comparison | production 允许 info 以上 |
| bounded queue | 满时 block/丢旧/丢新 |
| sink fan-out | console、file、network 的组合 |
| formatter flags | 哪种 pattern/schema |
| flush operation | 每条、按 level、周期、shutdown |

若把策略硬编码进机制，产品变化就要改底层代码；若只给机制不给安全默认值，调用者会各自制造不一致策略。

spdlog 通过构造参数、levels、sinks 和 formatter 暴露策略点，但最终应用仍需集中定义自己的 logging policy。

## 28.5 Dependency inversion 的真正作用

logger 面向 `sink` 抽象，而不必知道 rotating file、console 或 syslog 的具体细节：

```text
high-level logging policy → sink interface ← concrete I/O mechanisms
```

收益不是“用了虚函数显得高级”，而是 logger 的 fan-out/filter 逻辑不随每个输出目标变化，新的 sink 只需满足接口契约。

抽象也有成本：间接调用、动态分配、运行期错误面、难以 inline。只有当变化轴真实存在时，抽象才值得；不要为想象中的未来制造几十层接口。

## 28.6 编译期与运行期多态是变化时间的选择

选择 template/virtual/function object，可以问“变化发生在什么时候”：

```text
编译期已知且性能敏感 → template/static polymorphism
运行期由配置/插件决定 → virtual/type erasure
行为短小且需要传入 → callable/function object
```

spdlog 的 `base_sink<Mutex>` 把 mutex 类型放在编译期，因此 `_mt` 与 `_st` 可选择真实 mutex 或 no-op mutex；sink 接口本身用运行期多态，让 logger 保存异构 sinks。

这是一种混合架构，而非“模板和虚函数只能二选一”。

## 28.7 Ownership boundary 常常就是异步边界

同步调用可以借用，因为 callee 的执行区间嵌套在 caller 内。排队、保存 callback、跨线程、返回 future 都可能让执行逃出该区间。

```text
synchronous boundary: borrow may be enough
asynchronous boundary: own/copy/share, or prove a longer external lifetime
```

`log_msg` 到 `log_msg_buffer` 的转换就是一次架构性的 value boundary：上游可以用便宜 views，下游 queue 获得自包含 value。复制成本购买的是模块独立生命周期。

很多异步 bug 的根源，不是线程 API 不熟，而是没有在边界上重新分配所有权。

## 28.8 Synchronization boundary 决定可扩展性

锁的位置同时定义：

- 哪组状态必须一致；
- 临界区的成本；
- 并发度上限；
- callback 能否重入；
- lock ordering 的图。

`base_sink` 把 pattern formatting 和实际输出一起放进单 sink 锁内，获得简单的“同一实例串行”不变量。代价是慢 I/O 会延长锁持有时间，同一 sink 的并发调用无法并行。

如果把格式化移到锁外，可能提高并行度，却需要让 formatter 状态独立/线程安全，并证明最终写入不会交错。没有免费的缩小临界区。

## 28.9 Failure boundary 决定错误扩散

logger 在每个 sink 调用周围处理错误，可以把一个输出目标的失败局限在该分支，避免整个业务路径必然抛出。但这会形成 partial delivery，也可能让业务调用者不知道日志缺失。

设计错误边界时要选：

```text
propagate     让上层决定，可能干扰业务
contain       隔离失败，但必须有旁路告警
retry         可能阻塞、重复、扩大积压
fallback      备用路径也可能失败
fail-fast     适用于无法安全继续的关键契约
```

错误处理不是统一地“try/catch 越多越稳”，而是明确失败属于谁的责任。

## 28.10 Transaction boundary 不能靠愿望扩大

一个 sink 内的 mutex 只能构造该 sink 的原子临界区，不能把多个 sinks、多个文件和网络服务合成事务。

扩大 transaction boundary 需要协议：

```text
prepare all → durable decision → commit all → recover incomplete work
```

每增加一个参与者，失败组合与恢复状态都会增长。因此架构通常应让真正需要强一致的核心数据走事务存储，让诊断日志保持弱耦合，而不是用日志 fan-out 模拟数据库。

## 28.11 Registry 是便利边界，也是全局耦合

全局 registry 提供按名字查找、默认 logger、统一配置和 shutdown，很方便；代价包括：

- 初始化/销毁顺序成为隐式依赖；
- 测试之间可能共享残留状态；
- 名称冲突和全局配置传播；
- 无锁快路径带来额外并发契约；
- callback 重入可能与内部锁相互作用。

应用层可把 registry 限制在 composition root：程序启动时组装 logger，再通过构造函数把 logger/窄接口传给业务组件。这样业务逻辑不依赖任意可变全局状态。

## 28.12 Composition root：集中组装，分散使用

一个清晰的应用入口负责：

```text
读取配置
创建 sinks
设置 formatter/levels
创建 sync 或 async logger/thread pool
安装 error handler
把依赖传入服务对象
定义 shutdown 顺序
```

业务组件只看到满足所需契约的 logger，而不是到处创建文件、读取环境变量或替换全局默认对象。

这会让测试能传入 memory/null/test sink，也让生产策略变化不修改业务类。

## 28.13 Factory 负责构造，不应吞掉所有语义

factory 可以减少重复模板参数和注册步骤。但 factory 若同时读取全局配置、创建线程、打开文件、注册对象并启动后台任务，就会把许多失败和生命周期折叠到一个隐式调用。

评估 factory 时写出：

- 返回对象的所有权；
- 是否自动注册；
- 是否创建共享后台资源；
- 构造失败如何清理；
- 重复名称怎样处理；
- 测试能否绕过全局副作用。

便利 API 可以保留，但核心层应有显式可组合的构造路径。

## 28.14 Cache 是一个一致性协议

pattern formatter 缓存同一秒内的 `tm`，rotating sink 缓存 current file size，registry 缓存 default raw pointer。三者看似无关，本质都是：

```text
用较便宜的派生状态代替重复获取事实
```

每个 cache 都必须回答：

1. source of truth 是什么？
2. 何时刷新/失效？
3. 谁同步读写？
4. stale value 最坏后果是什么？
5. 外部主体会不会绕过本模块修改事实？

cache 不只是性能技巧，它增加了需要维护的一致性不变量。

## 28.15 Formatter compilation 是“解释一次，执行多次”

pattern formatter 构造/设置 pattern 时，将字符串解析成一组 flag formatter 对象。每条消息只遍历已编译操作，而不是重新解析 pattern。

```text
configuration path: pattern text → parse/validate → executable representation
hot path: message + compiled representation → bytes
```

这是编译器、正则表达式、SQL prepared statement 和路由表都使用的结构：把昂贵且稳定的分析移出热路径。

代价是配置对象可能含可变 cache，因此多个 sink 获取独立 clone，可以缩小同步与状态共享问题。

## 28.16 Build target 也是架构边界

CMake 中好的 target 不只是“某些 `.cpp` 文件”，而是一组可传递契约：

```text
headers + include paths + compile features + definitions
+ transitive link dependencies + install/export identity
```

消费者链接 `spdlog::spdlog` 或相应 header-only target，让构建属性沿依赖图传播。手工复制 `-I`、`-D`、库路径会让不同模块拥有不一致的编译世界，造成 ODR/ABI 问题。

因此构建系统不是项目最后的脚本，它描述了源代码模块在编译层面的真实依赖架构。

## 28.17 用变化场景检验架构

不要只看类图漂亮与否，拿变化来攻击它：

```text
把 console 换成 network，需要修改业务代码吗？
从 sync 切到 async，哪些 lifetime 契约改变？
新增 structured schema，formatter 还是 event model 需要变？
磁盘满时，失败会扩散到哪些线程？
做单元测试时，能否不打开真实文件和启动全局线程？
构建 shared library 时，哪些 ABI/definitions 需要传播？
```

若每个变化都穿透许多层，边界与变化轴没有对齐。

## 28.18 用故障场景检验架构

再从每个边界注入故障：

```text
format argument throws
formatter clone fails
queue full
worker starved
sink throws
file partial write / ENOSPC
rotation 中途失败
network partition
error handler reenters logging
shutdown while producers are active
```

记录故障是否被传播、隔离、重试、丢弃、计量，以及对象最终处于哪个状态。能画出失败状态机，才算真正理解架构。

## 28.19 “好架构”的可验证定义

对本项目，可以用以下标准而不是审美判断：

- 每个模块维护的状态和不变量清晰；
- ownership 与 concurrency 边界在接口中可见；
- policy 可替换而 mechanism 不需大改；
- failure 被限制在预期边界并可观测；
- hot path 没有不必要的全局依赖；
- 测试能替换外部世界；
- build target 传播完整使用契约；
- 未保证事项被明确写出。

最重要的一句话是：

> 好架构减少跨模块证明；它让错误的组合难以表达，让必要的前提难以忽略。

## 28.20 本章检验

1. 为什么 private member 并不自动等于 information hiding？
2. `base_sink<Mutex>` 与虚拟 sink 接口分别服务哪一种变化时间？
3. async boundary 为什么通常也是 ownership boundary？
4. registry 带来了哪些便利，又把哪些依赖变成全局隐式状态？
5. formatter 编译和 cache 各自减少什么成本，又增加什么不变量？
6. 为什么 CMake target 可以被视为编译层的模块契约？

下一章不再抽象讨论，而是回到源码逐条证明：[29 源码证明式走读](29-source-code-proofs.md)。
