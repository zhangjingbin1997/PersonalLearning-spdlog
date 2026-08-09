# 15：经典教材融合学习计划

本章把本教程、spdlog 源码和几类经典教材组合成一条 12 周路线。书名用于指出知识体系；具体章节编号、页码和示例因版本/译本不同，请按“主题关键词”找到对应内容。

文档中的教材内容均为围绕 spdlog 的重新讲解、对比与实验设计，不是原书替代品。最有效的方式是：教材建立模型，源码展示现实取舍，工具给出运行证据，练习让你自己完成一次。

## 15.1 教材—源码映射表

| 教材体系 | 重点主题 | spdlog 对应源码/工程 | 本教程 |
|---|---|---|---|
| 《深入理解计算机系统》 | 编译链接、ELF、内存层次、虚拟内存、系统 I/O、性能 | `CMakeLists.txt`、`src/`、compiled/header-only、file helper | [12 CSAPP 视角](12-csapp-systems.md) |
| 《Unix 网络编程》 | socket、地址解析、TCP/UDP、阻塞/非阻塞、短写、超时、signal | `details/tcp_client.h`、`udp_client.h`、network sinks | [13 Unix 网络编程](13-unix-network-programming.md) |
| 《C++ 并发编程实战》 | thread、mutex、condition variable、atomic、内存模型、并发设计 | `thread_pool`、`mpmc_blocking_q`、`base_sink`、atomic levels | [14 C++ 并发](14-cpp-concurrency.md) |
| 《Effective Modern C++》等现代 C++ 资料 | 类型推导、move、智能指针、lambda、接口与异常安全 | logger/sink/formatter/factory 的类型与所有权 | [16 C++ 地基](16-cpp-foundation-lab.md)、[17 模板与 ABI](17-templates-object-model.md) |
| 《设计模式》与架构资料 | Strategy、Factory、Template Method、Decorator、组合 | formatter、factory、base sink、dist/dup sinks | [04 架构](04-architecture.md) |
| 《Unix 环境高级编程》 | fd、stdio、进程、signal、线程、系统日志 | file helper、syslog/systemd sinks、CLOEXEC | [18 Unix 系统编程](18-unix-systems.md) |
| 算法与性能资料 | 容器不变量、parser、cache、复杂度、测量 | circular queue、registry、pattern、bench | [19 数据结构](19-data-structures-algorithms.md)、[20 性能工程](20-performance-engineering.md) |
| 测试/构建工程资料 | 构建图、单测、CI、安装导出、包消费 | CMake、Catch2、workflows、CPack | [21 工程工作流](21-engineering-workflow-ci.md)、[22 实验手册](22-workbook.md) |
| 程序语言/分布式系统方法 | 抽象机、不变量、线性化、故障模型、送达语义 | view、queue、thread pool、fan-out、flush/rotation | [23 第一性原理](23-first-principles.md) 至 [30 本质层实验册](30-deep-workbook.md) |

## 15.2 每个主题用“四遍法”

### 第一遍：教材模型

只回答基本问题。例如学 TCP 时先说清“可靠字节流、不保留消息边界”，不要立刻陷进所有 socket options。

### 第二遍：源码寻证

带着一个问题搜索：

```bash
rg -n 'getaddrinfo|send\(|MSG_NOSIGNAL' include/spdlog/details
```

在笔记中记录文件、符号和源码实际行为。若源码与教材的一般写法不同，先写出场景差异，不急着判谁错。

### 第三遍：工具观察

使用 `nm/readelf/strace/gdb/TSan` 等得到运行证据。工具输出要保留命令、版本和环境。

### 第四遍：自己实现

实现一个缩小版：mini logger、有界队列、TCP receiver、自定义 sink。最后用测试与失败注入证明边界行为。

每一遍输出一句话、一个图、一个实验，不要只划书。

完成某周的常规交付后，再用“本质卷”追问一次：

```text
第 1～2 周 → 23、24：对象存在的条件和接口契约是什么？
第 3 周   → 27、28：logger/sink 边界真正承诺什么？
第 5～6 周 → 26：flush、系统调用和网络 ACK 到了哪一层？
第 7 周   → 25：queue 与 shutdown 的证明依赖哪些前提？
第 8～12 周 → 29、30：用反例、故障注入和工具证据答辩。
```

## 15.3 12 周路线

### 第 1 周：建立工程工作流

学习：

- [00 学习方法](00-study-map.md)
- [01 第一次构建](01-first-build.md)
- C 与 C++ 翻译单元的基本概念

教材主题：程序如何被编译和链接；源文件与目标文件。

交付：从空 build tree 构建两种 example，保存 verbose 编译/链接命令，并能判断四类错误阶段。

### 第 2 周：C++ 对象与 RAII

学习：

- [02 从 C 跨到 C++](02-c-to-cpp.md)
- [05 生命周期](05-lifetime-errors.md)前半
- [16 C++ 地基实验室](16-cpp-foundation-lab.md)

教材主题：对象生命周期、资源管理、move、智能指针。

交付：画 logger/sink/formatter 所有权图；写一个 RAII `FILE*` wrapper；用测试证明异常路径也 close。

### 第 3 周：读懂同步架构

学习：

- [03 同步调用链](03-sync-call-chain.md)
- [04 架构](04-architecture.md)

教材主题：接口、组合、运行时/编译期多态、经典设计模式。

交付：GDB 断点验证调用栈；完成 collecting sink 的单线程版本；说明每个组件“不负责什么”。

### 第 4 周：源码到二进制

学习：

- [12 CSAPP 视角](12-csapp-systems.md)的编译、符号与 ELF 部分
- [07 CMake](07-cmake.md)的 target 传播
- [17 模板、对象模型与 ABI](17-templates-object-model.md)

教材主题：预处理、符号、重定位、静态/动态链接、ABI。

交付：用 `ar/nm/readelf/ldd` 写一份二进制解剖报告，解释 vtable、两个 sink 模板实例和 shared library 依赖。

### 第 5 周：内存与系统 I/O

学习：

- [12 CSAPP 视角](12-csapp-systems.md)的地址空间、cache、系统调用和缓冲部分
- [18 Unix 系统编程](18-unix-systems.md)
- file helper、stdout/file sinks

教材主题：存储层次、虚拟内存、Unix I/O、异常控制流。

交付：用 `strace` 比较每条 flush 与最后一次 flush；解释 fflush 和持久化的差异；用 ASan 暴露一次悬空 view。

### 第 6 周：TCP/UDP 基础

学习：

- [13 Unix 网络编程](13-unix-network-programming.md)前半
- tcp/udp client 源码

教材主题：地址结构、字节序、getaddrinfo、TCP stream、UDP datagram、短写。

交付：本地运行 network sink 与 receiver；画出 socket 生命周期；记录 TCP recv 分段/合并和 UDP 无接收者时的行为。

### 第 7 周：健壮网络程序

学习：

- [13 Unix 网络编程](13-unix-network-programming.md)后半

教材主题：非阻塞 connect、select、SO_ERROR、timeout、EINTR、SIGPIPE、应用层协议。

交付：设计一个长度前缀日志协议；写失败矩阵；解释当前 tcp sink 的重连为什么不是 exactly-once。

### 第 8 周：线程、mutex 与 condition variable

学习：

- [06 异步](06-async.md)
- [14 C++ 并发](14-cpp-concurrency.md)到 condition variable

教材主题：thread 生命周期、data race、happens-before、mutex、wait predicate。

交付：自己写有界 blocking queue；测试空、满、关闭、多 producer/consumer；所有 thread 明确 join。

### 第 9 周：atomic、内存序与并发所有权

学习：

- [14 C++ 并发](14-cpp-concurrency.md)的 atomic、shared_ptr 和 shutdown

教材主题：relaxed/acquire/release、发布、任务所有权、线程安全接口。

交付：解释 level 使用 relaxed 的证明；实现错误的 ready/data 例子并用理论修复；画 pool/logger/message 的强弱引用图。

### 第 10 周：过载、性能与测试

学习：

- [08 测试与调试](08-testing-debugging.md)
- async overflow、backpressure、锁粒度
- [19 数据结构](19-data-structures-algorithms.md)
- [20 性能工程](20-performance-engineering.md)

教材主题：并发测试、性能分析、Amdahl 思想、尾延迟。

交付：在三种 overflow policy 下做带丢弃统计的基准；跑 TSan；报告 workload、p50/p99、端到端时间而不是只报平均值。

### 第 11 周：构建、安装与消费

学习：

- [07 CMake](07-cmake.md)
- [09 安装与打包](09-install-package.md)
- [21 专业工程工作流](21-engineering-workflow-ci.md)

教材主题：模块边界、ABI、依赖传播、可复现交付。

交付：static/shared/header-only 三种构建；隔离 prefix；独立 consumer；CPack；解释安装成功为什么不能代替消费测试。

### 第 12 周：综合项目与答辩

学习：

- [10 渐进式项目](10-projects.md)
- [22 分级实验手册](22-workbook.md)

交付：mini-spdlog 或一次真实小变更，必须含：

- 架构图和所有权图；
- CMake targets；
- 单元/边界/失败/并发测试；
- 一个 Sanitizer；
- 安装包和独立 consumer；
- 性能报告；
- 已知限制和未来改进。

## 15.4 知识卡片模板

每学一个概念写一张卡片：

```text
概念：TCP 不保留消息边界
一句话：TCP 只交付有序字节流，应用必须 framing
源码证据：details::tcp_client::send；tcp_sink::sink_it_
实验：两次 send，receiver 改用小 buffer 多次 recv
常见误解：一次 send 对应一次 recv
工程后果：pattern 换行只是约定，payload 换行需转义
我还不懂：连接断开时部分消息怎样确认
```

卡片必须有源码证据和实验，避免变成术语抄写。

## 15.5 源码阅读报告模板

```text
问题：为什么 queue 需要两个 condition variables？

入口：mpmc_blocking_queue::enqueue/dequeue
共享状态：circular_q 的 empty/full/head/tail
同步：queue_mutex_；push_cv_；pop_cv_
不变量：size 不超过 capacity；只在持锁时改 q_
正常路径：...
失败/关闭路径：...
生命周期：item move 入队；worker move 出队
工具证据：TSan；GDB thread backtrace
结论：...
仍存在的限制：...
```

## 15.6 不同教材观点冲突时怎么办

经典教材常为讲清原理使用简化模型；成熟库还要兼容平台、旧编译器、性能和 API 历史。当两者看似冲突：

1. 确认讨论的是不是同一前提（阻塞/非阻塞、POSIX/Windows、C++ 版本）；
2. 查语言/系统 API 的正式契约；
3. 找源码注释、测试和版本历史的证据；
4. 写最小实验；
5. 区分 correctness requirement、性能选择和兼容 workaround。

例如“notify 应在解锁后”常是性能建议，不是无条件语法定律；源码的 MinGW 分支可能有具体平台原因。真正的学习不是把一句经验当规则，而是知道规则的适用条件。

## 15.7 推荐加入但不要同时展开的主题

完成主线后再选：

- Unix 环境：进程、fd 继承、signal、syslog/systemd；
- 操作系统：调度、page cache、文件系统一致性；
- 网络：TLS、拥塞控制、应用层重试与幂等；
- C++：allocator、type erasure、concepts、coroutine；
- 性能：benchmark 方法、硬件计数器、false sharing；
- 工程：CI 矩阵、包管理器、ABI 检查、reproducible build。

一次只选一个，并继续用“模型—源码—工具—实现”四遍法。

## 15.8 最终能力检查

- [ ] 能从 C++ 调用一直解释到目标文件、链接和系统调用。
- [ ] 能区分用户缓冲、内核缓冲和持久化。
- [ ] 能说明 TCP/UDP 的真实保证，以及 sink 没有提供的应用层保证。
- [ ] 能用 happens-before 解释队列，而不是说“加了锁所以安全”。
- [ ] 能说明 relaxed atomic 的适用边界。
- [ ] 能设计有限资源下的 backpressure/丢弃策略。
- [ ] 能用测试、Sanitizer 和系统工具分别提供不同证据。
- [ ] 能把库安装后交给独立 consumer，而不是依赖源码目录偶然成功。
- [ ] 能对一个设计写出收益、代价、前提与失败模式。

达到这些目标后，你获得的不只是“会用 spdlog”，而是一套可迁移到数据库、网络库、任务调度器和其他大型 C++ 项目的学习方法。
