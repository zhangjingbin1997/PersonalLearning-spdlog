# 用 spdlog 学 C++ 工程：从 C 基础到能读、能改、能交付

这套教程面向这样的读者：会写 C 的变量、分支、循环、数组、结构体和简单函数，但对 C++、多人项目、构建系统和测试体系还不熟。我们不会试图一次读完 spdlog，而是反复沿着几条真实路径运行、断点、阅读、修改和验证。

教程基于当前仓库 `v1.x` 分支、spdlog `1.17.0` 附近的源码编写。代码以后变化时，优先按文中给出的“类名/函数名”搜索，不要只依赖行号。

## 你最终会做到什么

完成后，你应该能够：

- 解释预处理、编译、链接，以及头文件库、静态库、动态库的区别；
- 看懂本项目中常见的类、继承、虚函数、模板、智能指针、移动语义和 RAII；
- 画出 `spdlog::info(...)` 到终端或文件的调用与数据流；
- 解释 logger、sink、formatter、registry、factory、thread pool 各自的职责；
- 用现代 target-based CMake 构建库、可执行程序和测试；
- 使用 Catch2、CTest、编译警告和 Sanitizer 定位问题；
- 安装、导出并打包一个 CMake 库，让另一个项目通过 `find_package` 使用它；
- 用 ELF、符号表、系统调用和存储层次解释程序在机器上怎样运行；
- 用 TCP/UDP、阻塞 I/O、短写、超时和应用协议分析网络日志可靠性；
- 用 C++ 内存模型、happens-before、条件变量和 atomic 证明并发代码为何安全；
- 用不变量、状态机、linearization point 和反例区分“观察到能跑”与“可证明正确”；
- 精确区分 async enqueue、sink 返回、`fflush`、`fsync`、TCP ACK 与应用 ACK 的保证边界；
- 仿照 spdlog 添加一个小功能，并用测试证明它正确。

## 推荐顺序

| 阶段 | 章节 | 可交付成果 |
|---|---|---|
| 第 0 阶段 | [00 学习方法与环境](00-study-map.md) | 会使用源码树、构建树和搜索工具 |
| 第 1 阶段 | [01 第一次构建](01-first-build.md) | 能独立配置、编译、运行例程 |
| 第 2 阶段 | [02 从 C 跨到 C++](02-c-to-cpp.md) | 能读懂核心头文件里的主要语法 |
| 第 3 阶段 | [03 一条同步日志的旅行](03-sync-call-chain.md) | 能讲清最重要的调用链和对象协作 |
| 第 4 阶段 | [04 架构与设计取舍](04-architecture.md) | 能识别接口、组合、策略、工厂和注册表 |
| 第 5 阶段 | [05 所有权、生命周期与错误](05-lifetime-errors.md) | 能分析智能指针、view、RAII 和异常安全 |
| 第 6 阶段 | [06 并发与异步日志](06-async.md) | 能解释生产者、队列、工作线程和溢出策略 |
| 第 7 阶段 | [07 CMake 工程](07-cmake.md) | 能为自己的库写出可维护的 CMake |
| 第 8 阶段 | [08 单元测试与调试](08-testing-debugging.md) | 能新增、筛选、调试测试并运行 Sanitizer |
| 第 9 阶段 | [09 安装、消费与打包](09-install-package.md) | 能完成“库作者 → 使用者”的交付闭环 |
| 综合实践 | [10 渐进式项目](10-projects.md) | 完成自定义 sink 与 mini-spdlog |
| 随手查 | [11 术语表与排错](11-glossary-troubleshooting.md) | 快速回忆术语和解决常见错误 |

完成基础主线后，进入经典教材专题：

| 教材视角 | 专题 | 用源码回答的问题 |
|---|---|---|
| 《深入理解计算机系统》 | [12 从源码到机器与操作系统](12-csapp-systems.md) | 翻译单元、ELF、符号、内存、cache、系统调用和缓冲怎样影响日志？ |
| 《Unix 网络编程》 | [13 TCP/UDP sinks](13-unix-network-programming.md) | socket、短写、非阻塞连接、SIGPIPE、消息边界和传输保证是什么？ |
| 《C++ 并发编程实战》等 | [14 C++ 内存模型与异步队列](14-cpp-concurrency.md) | mutex、condition variable、atomic、happens-before 和 shutdown 为何正确？ |
| 综合路线 | [15 经典教材融合计划](15-classic-books-roadmap.md) | 如何用 12 周完成“教材模型—源码证据—工具实验—自己实现”？ |

这些专题按经典教材的知识框架重新讲解并映射到当前源码，不大段摘录原书，也不绑定某个译本页码。教材用于建立系统模型，本仓库用于观察现实工程取舍，两者应配合学习。

为了把基础打得更牢，增加了七个加固章节：

| 加固方向 | 章节 | 掌握证据 |
|---|---|---|
| C++ 对象思维 | [16 C++ 地基实验室](16-cpp-foundation-lab.md) | 能拆声明、写类不变量、用 RAII 管理资源 |
| 模板与二进制 | [17 模板、对象模型与 ABI](17-templates-object-model.md) | 能解释 forward/SFINAE/ODR/vtable 并读模板错误 |
| Unix 系统 | [18 Unix 系统编程](18-unix-systems.md) | 能分析 fd/stdio、fork/CLOEXEC、时钟、signal、syslog |
| 数据结构 | [19 数据结构与算法](19-data-structures-algorithms.md) | 能写 queue/parser/cache 不变量和模型测试 |
| 性能 | [20 性能工程](20-performance-engineering.md) | 能区分调用与端到端指标，报告吞吐、尾延迟和丢弃 |
| 工程协作 | [21 工作流、CI 与发布](21-engineering-workflow-ci.md) | 能完成红测试、风险矩阵、安装消费和发布门禁 |
| 动手考核 | [22 分级实验手册](22-workbook.md) | 完成 16 个实验并提供代码、测试、证据和复盘 |

最后是“本质卷”。它不再横向罗列知识，而是要求你对源码结论写出前提、证明和反例：

| 本质问题 | 章节 | 你要证明的事情 |
|---|---|---|
| 第一性模型 | [23 状态、契约与保证](23-first-principles.md) | 任意组件都能还原为状态、不变量、所有权、顺序、资源和故障模型 |
| 语言规则 | [24 C++ 抽象机](24-cpp-abstract-machine.md) | 对象/存储/lifetime/UB/data race 为何约束真实程序 |
| 并发正确性 | [25 happens-before 与队列证明](25-concurrency-correctness-proofs.md) | queue 的 safety、linearizability、ordering 与 shutdown 前提 |
| 系统可靠性 | [26 内核 I/O 与持久化](26-kernel-io-reliability.md) | stdio、page cache、设备、socket 和远端应用各自承诺到哪层 |
| 产品语义 | [27 日志语义](27-logging-semantics.md) | filtering、partial delivery、ordering、flush 与审计边界 |
| 架构本质 | [28 边界、依赖与变化成本](28-architecture-boundaries.md) | ownership/synchronization/failure/build target 为什么都是架构边界 |
| 源码论证 | [29 源码证明式走读](29-source-code-proofs.md) | 15 个结论逐项写 Claim、Preconditions、Counterexample、Evidence |
| 深度考核 | [30 本质层实验册](30-deep-workbook.md) | 完成确定性并发实验、故障注入、系统 trace 与协议答辩 |

章节编号表示内容逐步扩充，不要求简单地从 00 一直读到 30。想学得扎实，推荐螺旋路线：

```text
A 语言地基：00 → 01 → 02 → 16
B 源码设计：03 → 04 → 05 → 17 → 19
C 系统边界：12 → 18 → 13
D 并发主线：06 → 14
E 工程交付：07 → 08 → 21 → 09
F 性能实战：20 → 10 → 22
G 本质证明：23 → 24 → 25 → 26 → 27 → 28 → 29 → 30
```

本质卷不是读完其他所有内容才能进入：完成 A、B 后先读 23、24；完成 D 后读 25；完成 C 后读 26、27；最后用 28、29 串起全仓库。每完成一条路线，就从第 22 或第 30 章选择对应实验，不要等“全部看完”才动手。第 15 章提供按周安排，适合需要固定学习节奏时使用。

## 每一章怎么学

每章至少做四件事：

1. **运行**：先让程序产生可观察的结果。
2. **预测**：读代码之前写下你认为会经过哪些对象。
3. **追踪**：用 `rg` 搜索符号，用调试器验证调用栈。
4. **复述与练习**：不用原文，向“昨天的自己”讲一遍，并提交一个小改动。

只看懂不等于会用。每个练习请在自己的学习分支完成，例如：

```bash
git switch -c learn/spdlog
git status --short
```

不要把学习实验混在项目自带的 `build/` 里。教程统一使用：

- `build/learn-debug`：日常 Debug 构建；
- `build/learn-tests`：测试和 Sanitizer 构建；
- `build/learn-release`：Release、安装和打包。

这些通常已被 `.gitignore` 忽略；源码和文档留在源目录，编译产物留在构建目录，这叫 **out-of-source build**。

## 阅读边界

第一遍重点阅读：

```text
include/spdlog/spdlog.h
include/spdlog/logger.h + logger-inl.h
include/spdlog/sinks/sink.h + base_sink.h
include/spdlog/sinks/basic_file_sink.h
include/spdlog/pattern_formatter.h
include/spdlog/details/registry.h
include/spdlog/details/thread_pool.h
tests/
CMakeLists.txt
```

第一遍暂时跳过 `include/spdlog/fmt/bundled/`。它是随项目附带的 fmt 库源码，规模大且模板技巧密集；先把它当成“把参数格式化成字符”的可靠组件。等你能独立完成第 10 章，再回头研究它。

## 进度自检

不要用“看完几章”衡量进度。下面每项能脱稿完成才算掌握：

- [ ] 从空构建目录编译并运行 `example`。
- [ ] 不看源码画出同步日志对象图和调用顺序。
- [ ] 解释为什么 formatter 用 `unique_ptr`，sink 常用 `shared_ptr`，thread pool 在 logger 内用 `weak_ptr`。
- [ ] 解释 `_mt` 与 `_st` 的差别及错误使用 `_st` 的后果。
- [ ] 写一个自定义 sink，并至少写三个测试。
- [ ] 通过 ASan/UBSan 运行测试。
- [ ] 将库安装到非系统目录，让一个独立 consumer 用 `find_package` 找到它。
- [ ] 用 CPack 生成 `.tar.gz` 或 `.zip` 包并检查内容。
- [ ] 用 `nm/readelf/ldd/strace` 解释一次真实构建和 I/O。
- [ ] 说清 TCP 与 UDP 的保证，以及 tcp sink 没有提供的应用层 ACK/持久化保证。
- [ ] 用 happens-before 而不是“应该没问题”解释异步队列的可见性。
- [ ] 为 queue enqueue/dequeue 指出 linearization point，并区分 safety 与 liveness。
- [ ] 证明同步 `log_msg` 的借用区间安全、异步 `log_msg_buffer` 的拥有关系安全。
- [ ] 列出 thread pool 正常 drain 的前提，并给出任一前提被删除后的反例。
- [ ] 解释普通 sink flush 为何不能推出掉电持久化，multi-sink 为何不是事务。
- [ ] 能读懂 forwarding reference、SFINAE、dependent name 和 ODR 错误。
- [ ] 能给 registry、ring queue、pattern parser 和 rotation cache 写出不变量。
- [ ] 性能报告同时包含 workload、分布、processed 与丢弃数据。
- [ ] 至少完成第 22 章 Level A、B，每项达到 3 分。
- [ ] 从第 29 章任选三个结论独立重写证明，并完成第 30 章至少四个故障/并发实验。

遇到问题时，保留完整的命令和第一条错误信息。工程能力很大一部分，就是把“它不工作”变成可重复、可定位的问题。
