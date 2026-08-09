# 12：用 CSAPP 的视角看 spdlog——从源码到机器与操作系统

本章借鉴《深入理解计算机系统》（CSAPP）的知识框架，但内容是围绕当前仓库重新组织的讲解和实验，不是原书摘录。不同版本章节编号可能不同，因此按主题学习：编译链接、程序表示、存储层次、虚拟内存、系统级 I/O、并发与性能。

完成本章后，你应该能把一句 `spdlog::info(...)` 同时放进三张图里：C++ 对象调用图、编译链接图、运行时数据与 I/O 图。

## 12.1 第一张图：源代码怎样变成进程

先用一个近似但实用的流水线：

```text
example.cpp
  │ 预处理：#include、宏、条件编译
  ▼
翻译单元
  │ 编译：类型检查、优化、生成汇编/机器指令
  ▼
example.cpp.o ─┐
               ├─ 链接：解析符号、重定位、合并节
libspdlog.a ───┤
libstdc++ 等 ──┘
  ▼
ELF 可执行文件
  │ 装载器映射代码/数据和共享库，建立进程地址空间
  ▼
运行中的 example 进程
```

CMake 负责描述和生成这条流水线，编译器、汇编器、链接器、装载器才执行相应阶段。

观察真实命令：

```bash
cmake --build build/learn-debug --target example --verbose -j 1
```

在输出中区分两类命令：带 `-c` 的命令只生成 `.o`；最后把许多 `.o/.a` 组合成 executable 的是链接命令。

## 12.2 预处理为何影响 C++ 工程规模

查看预处理结果：

```bash
c++ -std=c++11 -Iinclude -E example/example.cpp \
  -o /tmp/spdlog-example.ii
wc -l example/example.cpp /tmp/spdlog-example.ii
```

一个几百行 `.cpp` 经递归包含后可能成为巨大的翻译单元。header-only 模式让 spdlog 实现随头文件进入每个 consumer 翻译单元，因此：

- 使用简单，不需要独立链接库；
- 模板与 inline 优化机会多；
- 多个 `.cpp` 可能重复解析/实例化相同代码，编译时间上升；
- 修改公共头文件会触发大范围重编译。

compiled 模式用 `SPDLOG_COMPILED_LIB`、`SPDLOG_INLINE` 等宏改变实现组织，把一部分机器码集中进库。这正是第 1、7 章两种 target 背后的系统原因。

## 12.3 目标文件、静态库和符号表

静态库本质上是目标文件归档。Debug 构建默认带 `d` 后缀：

```bash
ar t build/learn-debug/libspdlogd.a | sed -n '1,40p'
nm -C build/learn-debug/libspdlogd.a | \
  rg 'logger::sink_it_|thread_pool::post_log|basic_file_sink' | sed -n '1,80p'
```

`nm -C` 的 `-C` 会把 C++ mangled name 还原为较可读的类、命名空间和参数类型。常见符号类型可先这样理解：

- `T/t`：位于代码区的已定义符号；
- `U`：本目标尚未定义，等待链接器从别处解析；
- `W`：弱符号，模板/inline 实例常见，链接器会按规则合并；
- `B/D/R`：未初始化数据、已初始化数据、只读数据。

不要把 C++ name mangling 当成“加密”。它把命名空间、重载参数等编码进符号名，链接器才能区分多个同名函数。ABI 不同可能导致编码、对象布局和异常机制不同，所以“头文件能编译”不保证任意二进制组合兼容。

## 12.4 ELF、节、段与装载

在 Linux 上观察 executable：

```bash
file build/learn-debug/example/example
readelf -h build/learn-debug/example/example
readelf -S build/learn-debug/example/example | sed -n '1,100p'
readelf -d build/learn-debug/example/example | sed -n '1,100p'
ldd build/learn-debug/example/example
```

先建立区别：

- **section（节）**主要服务链接，例如 `.text`、`.rodata`、`.data`、符号/重定位信息；
- **segment（段）**主要服务装载，告诉操作系统哪些范围按何种权限映射；
- `ldd` 展示运行时需要装载的共享库；静态 `libspdlog.a` 中被选中的代码已经进入 executable，不会作为单独运行时依赖出现。

虚函数还会产生 vtable/typeinfo 相关符号。执行：

```bash
nm -C build/learn-debug/libspdlogd.a | rg 'vtable for spdlog::sinks' | sed -n '1,40p'
```

这能把第 2 章的“运行时多态”连接到二进制表示：对象中的虚表指针和只读区中的函数表支持通过 `sink*` 调用实际派生函数。具体 ABI 细节属于平台约定，不由 C++ 标准逐字规定。

## 12.5 进程地址空间与对象生命周期

用简化图理解常见对象位置：

```text
高地址
┌──────────────────────────┐
│ 每个线程的栈             │ log_ 的局部对象、调用帧
├──────────────────────────┤
│ mmap 区/共享库           │ libstdc++、动态映射
├──────────────────────────┤
│ heap                     │ make_shared 对象、vector 扩容
├──────────────────────────┤
│ data/bss                  │ 全局/静态可写状态
├──────────────────────────┤
│ rodata/text               │ 字符串常量、机器指令
└──────────────────────────┘
低地址
```

这只是概念图，优化器可能消除对象或改变实际布局。关键不是死记地址方向，而是区分**存储持续期**和**所有权**：

- `logger::log_()` 的 `memory_buf_t buf` 是局部对象，函数返回时析构；
- `memory_buf_t` 在 fmt 模式下为小消息预留约 250 字符的内置容量，较大消息才需要额外动态存储；
- `log_msg::payload` 只是 view，不能比 `buf` 活得久；
- `make_shared<logger>` 创建的对象通常在动态存储期，最后一个强引用释放时析构；
- registry 的生命周期接近进程级全局状态，但仍应通过明确 shutdown 管理。

“栈一定快、堆一定慢”是过度简化。真实代价还包括分配器、缓存局部性、对象大小、访问模式和优化。先用生命周期语义选择存储，再用测量优化。

## 12.6 存储层次与日志性能

现代系统的访问成本大致呈层次：寄存器、CPU cache、内存、page cache、持久化设备、网络。日志路径会跨越多个层次：

```text
格式参数/对象
  → CPU 与 cache 中的格式化
  → 用户态 memory buffer
  → stdio buffer
  → write/send 系统调用边界
  → 内核 page/socket buffer
  → 文件系统/设备或网络
```

几个直接映射：

- `circular_q` 用连续 `vector` 预分配队列，减少频繁分配，并有较好的顺序局部性；
- 小缓冲优化避免大多数短消息进行 heap allocation；
- async 把 sink 格式化和 I/O 移到 worker，但前台仍需过滤、参数格式化、复制和入队；
- 多线程争用同一 sink mutex 会导致 cache line 在核心之间转移，并产生等待；
- 日志级别的早期过滤避免无用格式化，是“最快的工作是根本不做”的例子。

缓存命中不是源码属性，而是数据布局与运行时访问共同结果。不要仅看到 `vector` 就断言整体一定更快；要在代表性 workload 下测量。

## 12.7 用户态缓冲、系统调用与 page cache

打开 [include/spdlog/details/file_helper-inl.h](../../include/spdlog/details/file_helper-inl.h) 和 `details::os::fwrite_bytes`。文件 sink 主要通过 C stdio 的 `FILE*`/`fwrite`/`fflush`：

```text
spdlog buffer → FILE 用户态缓冲 → write 系统调用 → 内核 page cache → 存储设备
```

因此三个概念不同：

- `logger->flush()`：要求 sink 把其用户态缓冲向下刷新；
- `fflush()`：把 stdio 缓冲交给内核；
- `fsync()`：要求内核把指定文件的脏数据推进到持久化层，语义与成本更强。

当前普通 file sink 的 flush 不等于每条日志都执行 `fsync`。进程崩溃、操作系统崩溃和机器掉电是三个不同故障模型。spdlog 适合日志，不应被误当成事务存储。

用系统调用追踪验证：

```bash
strace -f -e trace=openat,write,close,fsync,fdatasync \
  ./build/learn-debug/example/example 2>&1 | sed -n '1,160p'
```

某些环境没有 `strace` 或禁止 ptrace；这属于工具权限，不代表程序错误。观察时比较“调用了多少次日志 API”和“出现多少次 write”，理解缓冲如何合并工作。

## 12.8 用户态与内核态切换

普通函数调用仍在用户态；`write/send/open/connect` 等需要内核服务，会通过系统调用进入内核。系统调用不是“必然发生一次完整线程切换”，但确实跨越保护边界并有额外开销。

把许多小日志合并、使用缓冲、减少 flush，可以降低系统调用频率；代价是消息在缓冲中停留更久，故障时可能损失更多。性能与可靠性经常是约束下的取舍，不是单向优化。

## 12.9 虚拟内存帮助了什么

每个进程看到自己的虚拟地址空间。`shared_ptr` 保存的是进程地址空间中的指针；这些地址不能直接发送给另一个进程或写盘后在下次运行复用。网络/文件输出必须序列化成字符或协议数据。

虚拟内存还让共享库、文件映射、按需分页成为可能。程序首次执行冷代码/首次触碰新页时可能产生 page fault，造成尾延迟。基准测试通常需要区分冷启动和稳态，并明确是否把文件系统 cache 计入结果。

## 12.10 异常控制流、errno 与 signal

系统调用失败常返回 `-1` 并设置线程相关的 `errno`。正确代码通常应尽快保存 errno，再做可能覆盖它的其他调用。网络 client 在错误路径把 errno 包进 `spdlog_ex`，并用 RAII 关闭 fd。

signal handler 是特殊异步执行环境。大多数 C++ 标准库操作、分配、mutex、fmt 和 spdlog API 都不是 async-signal-safe。不要在崩溃 signal handler 中直接调用普通 logger；这可能死锁、二次崩溃或访问不一致状态。若确实需要信号安全路径，只能使用平台明确保证的少量操作并设计专门机制。

异常、signal、系统调用错误码是不同错误机制：

- C++ exception 在语言栈展开规则内传播；
- `errno` 描述最近失败的系统接口，读取时机重要；
- signal 可在异步点打断普通控制流，限制最严格。

## 12.11 用 Amdahl 思想看优化

假设一次日志调用时间中：格式化占 40%，锁等待占 10%，I/O 占 50%。即使把 I/O 部分无限加速，理论上调用总耗时也只能降到原来的约一半。若 debug 日志占调用的 90% 且最终被过滤，提前过滤可能比优化文件写更有价值。

这不是让你先猜百分比，而是提醒：

1. 先定义指标：调用延迟、吞吐、CPU、还是落盘时间；
2. 用 profiler/benchmark 找热点比例；
3. 优化占比大的部分；
4. 再测正确性、尾延迟和资源使用是否退化。

可选实验：

```bash
perf stat ./build/learn-release/example/example
perf record -g ./build/learn-release/example/example
perf report
```

虚拟机/容器可能限制 `perf_event`。不要为了得到一个数字而在 Debug、终端输出和冷 cache 条件下比较库的极限性能。

## 12.12 本章实验单

### 实验 A：从符号证明两种多态

1. `nm -C` 找 sink 的 vtable，证明存在运行时多态设施。
2. 找 `basic_file_sink<std::mutex>` 与 `<null_mutex>` 两种符号，证明模板产生不同具体类型。
3. 解释为什么某些模板符号是 `W`，而 `logger::sink_it_` 可能是 `T`。

### 实验 B：静态与动态依赖

1. 分别构建 static/shared spdlog。
2. 对两个 consumer 执行 `ldd`、`readelf -d`。
3. 临时移动 shared library 后观察运行时错误，再恢复。
4. 用自己的话区分链接期“找不到符号”和运行期“找不到共享对象”。

### 实验 C：缓冲与系统调用

1. 写 N 条短日志，每条 flush；用 `strace -c` 统计系统调用。
2. 改成末尾只 flush 一次。
3. 比较 write 次数、耗时与故障损失窗口。
4. 不要把输出到终端与输出到普通文件混为同一 workload。

### 实验 D：编译成本

1. 用 `time cmake --build ...` 比较 compiled/header-only consumer 的干净构建。
2. 修改一个公共头文件后再比较增量构建。
3. 记录翻译单元数量、并行度和 Debug/Release，避免只报一个无上下文数字。

## 12.13 与其他章节连接

- C++ 生命周期：[05 所有权、生命周期与错误](05-lifetime-errors.md)
- async 与内存层次：[06 并发与异步日志](06-async.md)
- target 与链接：[07 CMake](07-cmake.md)
- install 与动态库：[09 安装、消费与打包](09-install-package.md)
- 网络系统调用：[13 Unix 网络编程](13-unix-network-programming.md)
- C++ 内存模型：[14 C++ 并发编程](14-cpp-concurrency.md)
