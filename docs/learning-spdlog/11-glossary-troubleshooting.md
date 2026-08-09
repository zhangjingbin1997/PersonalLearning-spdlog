# 11：术语表与常见排错

这是一份随手查，不要求顺序阅读。排错时先保留完整命令和**第一条**错误，不要只截最后一行 `build failed`。

## 11.1 C/C++ 与架构术语

| 术语 | 在本项目中的直观含义 |
|---|---|
| translation unit | 一个 `.cpp` 经预处理递归展开头文件后的编译单位 |
| declaration / definition | 声明告诉编译器名字和类型；定义提供实体/实现 |
| ODR | One Definition Rule；同一实体的定义必须满足语言规则，header-only 尤其要关注 inline/template |
| ABI | 编译后二进制层面的调用、布局、符号规则，不等同于源代码 API |
| RAII | 用对象构造/析构绑定文件、锁、内存、线程等资源生命周期 |
| value semantics | 对象像普通值一样复制/移动/销毁，如 `string`、`vector` |
| ownership | 谁负责让对象存活与最终销毁 |
| view | 只借用一段数据，不拥有；底层失效后 view 也失效 |
| runtime polymorphism | 通过 virtual 接口在运行时选择实际派生行为，如 `sink` |
| compile-time polymorphism | 通过模板在编译期生成类型/行为，如 `base_sink<Mutex>` |
| strategy | 把可替换算法放进接口对象，如 formatter |
| composition | 一个对象持有/组合其他对象，如 logger 的 sinks |
| factory | 集中正确创建与组装对象 |
| registry | 通过名字/全局入口管理对象集合，方便但引入共享状态 |
| thread-safe | 在声明的并发契约内不会数据竞争；不自动等于操作原子或顺序符合直觉 |
| invariant | 每个公开操作边界都必须成立的状态命题，如 `0 <= queue.size <= capacity` |
| precondition / postcondition | 调用者在操作前必须满足什么；操作成功后实现保证什么 |
| safety / liveness | “坏事不发生”与“好事最终发生”；互斥可能帮助前者但不自动保证后者 |
| happens-before | C++ 抽象机中跨线程的有序可见关系，不等同于墙钟上看起来先发生 |
| linearization point | 并发操作在调用和返回之间可被视为瞬间生效的状态改变点 |
| data race | 无 happens-before 的冲突内存访问且至少一个写、又非适当 atomic；在 C++ 中是 UB |
| failure model | 明确考虑函数错误、进程/OS crash、掉电、网络分区等哪些故障 |
| durability | 在指定故障模型下，已确认状态能否在故障后恢复；`fflush` 不自动等于掉电持久化 |
| delivery semantics | at-most-once、at-least-once、exactly-once effect，必须同时写明起止边界与重试协议 |
| transaction | 多个变化全有全无并可恢复的协议；多个局部 mutex 不会自动形成跨 sink 事务 |
| backpressure | 下游处理不过来时，让上游等待；async `block` 就会反压 |
| header-only | 实现随头文件在 consumer 翻译单元编译，不代表“不编译” |
| static library | 链接时把所需目标代码纳入 executable/shared library |
| shared library | 运行时装载的共享二进制，涉及导出符号和运行时搜索路径 |
| target | CMake 中带源码、属性、依赖和使用要求的构建节点 |
| imported target | 从已安装 package 导入、代表外部库的 target |
| generator expression | CMake 在生成/构建上下文按条件求值的 `$<...>` 表达式 |
| install prefix | 安装树根，如 `<prefix>/include`、`<prefix>/lib` |

## 11.2 常见编译/链接错误

### 找不到 `spdlog/spdlog.h`

检查顺序：

```bash
cmake --build build/learn-debug --target example --verbose -j 1
```

观察编译命令是否带正确 `-I.../include`。若使用 CMake，不要先手工加全局 `-I`；确认 consumer 是否链接了 `spdlog::spdlog` 或 `spdlog::spdlog_header_only`。

### `undefined reference` 到 spdlog/fmt/pthread

这通常是链接阶段：

- 使用 compiled 头文件却没链接 `spdlog::spdlog`；
- 手工编译遗漏 `SPDLOG_COMPILED_LIB` 或依赖；
- 外部 fmt 与 bundled/std::format 配置不一致；
- 静态库链接顺序/传播丢失；
- 混用了不同 build/install 中的头文件与库。

先查看 verbose 链接命令和 CMake cache，不要把所有可能库盲目追加一遍。

### `multiple definition`

常见原因：把非 inline 普通函数定义放进头文件并被多个 `.cpp` 包含；或同一 `.cpp` 被重复加入 target。模板和 inline 函数有专门的 ODR 规则，普通外部链接函数没有。

### 格式串相关编译错误很长

先把调用缩到：

```cpp
spdlog::info("{}", value);
```

确认 `value` 是否有 fmt formatter、`operator<<` 适配是否启用、格式说明符是否匹配类型。模板错误从最靠近自己代码的第一处 `required from here`/constraint failure 开始看，不要从最后一百行倒推。

## 11.3 CMake 常见问题

### 改了 `-D` 但行为没变

确认你配置和构建的是同一个 `-B` 目录：

```bash
cmake -LA -N build/learn-debug | rg '选项名'
```

CMake cache 属于构建目录。若工具链、生成器或根本依赖策略变化很大，创建新的明确命名构建目录。

### `Could not find Catch2`

当前测试 CMake 会先 `find_package(Catch2 3 QUIET)`，失败后 FetchContent。检查：

- 是否允许首次下载；
- 公司代理/证书/镜像设置；
- 是否预装的是 Catch2 2 而项目要求 3；
- `CMAKE_PREFIX_PATH`/`Catch2_DIR` 是否指对前缀或 config 目录。

离线工程应预先供应固定版本依赖，而不是临时改成任意系统版本。

### `find_package(spdlog)` 找到了错误版本

```bash
cmake --debug-find-pkg=spdlog -S consumer -B consumer-build
```

检查搜索到的 `spdlogConfig.cmake` 路径、`CMAKE_PREFIX_PATH`、`spdlog_DIR` 和旧 cache。不要同时从源码 `add_subdirectory` 又 `find_package` 两份 spdlog。

### 不知道 target/选项/产物

```bash
cmake --build build/learn-debug --target help
cmake -LA -N build/learn-debug
find build/learn-debug -type f -perm -111
```

## 11.4 运行期与并发问题

### 日志没有出现

按顺序检查：

1. 编译期 `SPDLOG_ACTIVE_LEVEL` 是否剔除了宏调用；
2. logger level 是否允许；
3. sink level 是否允许；
4. pattern/目标文件是否是你以为的那个；
5. 是否需要 flush/shutdown；
6. 异步队列是否丢弃/覆盖，counter 是否增加；
7. 自定义错误 handler 是否吞掉了 sink 错误。

### 文件为空但程序没报错

先显式 `logger->flush()`，确认路径和当前工作目录，再检查 logger 是否仍存活。测试里不要假设换行固定为 `\n`，使用项目平台 EOL helper 或按行验证。

### async logger 报 thread pool 不存在

`async_logger` 弱引用 pool。确保拥有 pool 的 `shared_ptr` 或全局 registry 在 logger 工作期间仍存活，并避免过早 `shutdown()`/替换初始化关系。

### 偶发崩溃或乱码

重点查自定义 sink 是否保存了 `msg.payload`、logger name 或 source location 的裸 view/指针。跨调用保存要复制。开启 ASan/UBSan，并用最小消息/线程数复现。

### 偶发少日志

检查 overflow policy 和 `overrun_counter()`/`discard_counter()`。异步函数返回只表示入队（或被策略丢弃），不表示已经落盘。正常退出前明确 flush/shutdown。

### 程序卡住

可能是 block 策略反压、重复锁非递归 mutex、锁内 callback 又进入同一 sink、线程析构 join 等待。用调试器暂停所有线程并查看 backtrace：

```gdb
thread apply all bt
```

画“哪个线程持有什么锁、等什么条件”，比盲目增加 sleep 更有效。

## 11.5 一套最小诊断模板

提问或记录 bug 时包含：

```text
目标：我预期看到什么
实际：实际看到什么（完整第一条错误）
源码版本：git log -1 --oneline
平台/编译器：cmake --version；c++ --version
配置命令：完整 cmake -S/-B/-D
构建命令：完整 cmake --build
最小复现：最小 main/test
尝试过什么：以及结果怎样变化
```

这会把“我的工程坏了”变成别人和未来的你都能重复的问题。

## 11.6 回到主线

- 不会构建：[01 第一次构建](01-first-build.md)
- C++ 语法陌生：[02 从 C 跨到 C++](02-c-to-cpp.md)
- 不懂消息去哪：[03 同步调用链](03-sync-call-chain.md)
- 不懂对象怎么拆：[04 架构](04-architecture.md)
- 遇到悬空/释放问题：[05 生命周期](05-lifetime-errors.md)
- 遇到并发/丢日志：[06 异步](06-async.md)
- 不懂 target/依赖：[07 CMake](07-cmake.md)
- 不会验证修复：[08 测试与调试](08-testing-debugging.md)
- 不会交付给别人：[09 安装与打包](09-install-package.md)
- 想理解二进制、内存和系统调用：[12 CSAPP 视角](12-csapp-systems.md)
- 想理解 TCP/UDP sinks：[13 Unix 网络编程](13-unix-network-programming.md)
- 想严格理解线程与内存模型：[14 C++ 并发](14-cpp-concurrency.md)
- 想把经典教材排成课程：[15 融合学习计划](15-classic-books-roadmap.md)
- C++ 声明、对象和 RAII 仍不牢：[16 C++ 地基实验室](16-cpp-foundation-lab.md)
- 被模板错误、SFINAE、ODR 卡住：[17 模板、对象模型与 ABI](17-templates-object-model.md)
- 想补 fd、进程、时钟、signal：[18 Unix 系统编程](18-unix-systems.md)
- 想练不变量、ring queue、parser：[19 数据结构与算法](19-data-structures-algorithms.md)
- 想正确做 benchmark：[20 性能工程](20-performance-engineering.md)
- 想学 CI、review 和发布：[21 工程工作流](21-engineering-workflow-ci.md)
- 想直接开始分级动手：[22 实验手册](22-workbook.md)
- 想从状态、契约和故障模型重新理解全项目：[23 第一性原理](23-first-principles.md)
- 想理解对象 lifetime、UB 和 data race 的语言根源：[24 C++ 抽象机](24-cpp-abstract-machine.md)
- 想证明 queue、sink 与 shutdown：[25 并发正确性](25-concurrency-correctness-proofs.md)
- 想分清 flush、fsync、TCP ACK 与持久化：[26 内核 I/O](26-kernel-io-reliability.md)
- 想定义过滤、顺序、送达和审计契约：[27 日志语义](27-logging-semantics.md)
- 想用变化成本判断架构边界：[28 架构本质](28-architecture-boundaries.md)
- 想直接按源码练习“结论—前提—反例”：[29 源码证明](29-source-code-proofs.md)
- 想做故障注入和综合答辩：[30 本质层实验册](30-deep-workbook.md)
