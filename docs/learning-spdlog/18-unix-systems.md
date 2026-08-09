# 18：Unix 系统编程与可移植性——用 APUE 视角读日志库

本章沿《Unix 环境高级编程》（APUE）的主题，把文件描述符、stdio、目录、进程继承、时间、signal、syslog 和可移植性映射到 spdlog。内容是源码导向的重新讲解。

## 18.1 fd 与 `FILE*` 是两层抽象

Unix kernel 用小整数 file descriptor（fd）表示进程打开的文件、socket、pipe 等。C stdio 再用 `FILE*` 包住 fd，增加用户态缓冲、错误/EOF 状态和锁。

```text
FILE* ── fileno() ──> fd ──> 内核 open-file description ──> inode/socket 等
```

spdlog file helper 使用 `FILE*`：

- `fopen` 创建 stream；
- `fwrite`/`fwrite_unlocked` 写用户态 stream；
- `fflush` 刷到 kernel；
- `fileno + fsync` 可请求更强持久化；
- `fclose` flush 并释放 stream/fd。

不要混用同一 fd 上的 `write` 和 `FILE*` buffered I/O，除非理解并协调文件偏移与缓冲；否则顺序可能出乎预期。

## 18.2 `fwrite_unlocked` 为什么需要外层锁

stdio 的普通 `fwrite` 通常对 stream 做内部同步。项目检测平台支持后可使用 `fwrite_unlocked`/Windows 对应接口减少重复锁，因为 `_mt` sink 的 `base_sink` 已在外层持有 mutex。

这是一种分层优化，其正确前提是：没有绕过 sink mutex 的并发代码直接操作同一个 `FILE*`。`_st` 使用 null mutex 时更要保证只有单线程/外部同步访问。

“unlocked 更快”不能脱离所有权和访问路径单独选择。

## 18.3 打开模式、追加与截断

文件打开行为影响数据：

- truncate 会把现有文件长度变为 0；
- append 让写入位于末尾；
- binary/text 在 Windows 换行转换上有差别；
- 权限、umask、目录存在性会让 open 失败。

阅读 `file_helper::open` 时记录：打开模式怎样由 `truncate` 决定，失败重试多少次，每次等待多久，错误最终携带哪个 errno。

多个进程写同一个日志文件不是 `_mt` 能解决的问题。`std::mutex` 只同步同一进程内共享该 mutex 的线程；跨进程要使用明确的文件锁/单独 agent/每进程文件等设计。

## 18.4 errno 的保存时机

许多 Unix API 失败返回 sentinel 并设置 errno。成功调用不保证清零 errno，其他函数又可能覆盖它。因此：

```cpp
if (call() == -1) {
    int saved_errno = errno;
    cleanup_that_may_touch_errno();
    report(saved_errno);
}
```

网络 client 在 connect 尝试中保存 `last_errno`，因为后续 close/下一次尝试可能改变 errno。错误信息应同时包含高层上下文（连接哪个 host/打开哪个文件）和低层错误码。

不要在调用成功后仅检查 errno；必须先看该 API 的返回契约。

## 18.5 目录创建是一段路径算法

日志文件 `logs/app/run.log` 的父目录可能不存在。`create_dir` 需要：

1. 识别平台路径分隔符；
2. 从前向后处理每段父路径；
3. 已存在目录视为成功；
4. 文件与目录同名要报错；
5. 并发创建时正确处理“别人刚创建”；
6. Windows drive/UNC 与 Unix 根路径语义不同。

查看 `details::os::create_dir` 与 [tests/test_create_dir.cpp](../../tests/test_create_dir.cpp)。路径算法最容易在空路径、尾分隔符、根目录和已有普通文件处出错。

现代应用代码可考虑 `std::filesystem`，但项目最低 C++11，因此保留平台实现。

## 18.6 rename、remove 与日志轮转

rotating sink 大致执行：关闭/flush 当前文件，把 `.N-1` 逐级 rename 为 `.N`，再重开当前文件。

同一文件系统内 rename 通常提供较强的原子名称替换语义，但仍要考虑：

- Windows 对已打开文件与已存在目标的规则不同；
- 跨文件系统 rename 可能失败；
- 崩溃发生在一系列多文件 rename 中间，整个轮转不是事务；
- 其他进程持有旧 fd 时仍可能继续写旧 inode；
- 权限、杀毒软件、磁盘满都可失败。

阅读 [include/spdlog/sinks/rotating_file_sink-inl.h](../../include/spdlog/sinks/rotating_file_sink-inl.h) 的 `rotate_()`，为每一步写失败后文件集合可能处于什么状态。

## 18.7 进程、fork 与 fd 继承

`fork` 后子进程继承父进程 fd 表的副本，指向相同 kernel open-file descriptions。后果：

- 文件偏移可能共享影响；
- socket 连接因子进程仍持有而不能及时关闭；
- 两个进程可能无协议地写同一 stream；
- 父进程中的 mutex 状态在多线程 fork 后可能危险。

`exec` 默认保留没有 close-on-exec 的 fd。项目的 `SPDLOG_PREVENT_CHILD_FD` 及 socket 中 `CLOEXEC` 相关代码就是在控制这个边界。

多线程程序 fork 后、exec 前只能安全调用非常有限的 async-signal-safe 函数。不要在 child 中直接使用继承来的复杂 C++ logger；更稳妥的是尽快 exec，或在 child 重建明确资源。

## 18.8 PID 与 thread id

进程 id 标识进程；C++ `std::thread::id`、pthread id、Linux kernel TID 是不同层次标识。spdlog 的 `details::os::thread_id()` 为各平台选择实现，并可能用 thread-local cache 减少每条日志查询成本。

日志中的 thread id 适合关联同一进程内执行流，不应自动当作全局永久身份：

- 线程结束后 id 可能复用；
- 跨进程需要 PID/实例 id；
- 跨服务链路需要 request/trace id；
- 容器重启后身份空间变化。

## 18.9 thread-local storage

`thread_local` 让每个线程拥有变量实例，适合缓存 thread id 或线程上下文。代价与边界：

- 每线程占用存储；
- 初始化/析构发生在线程生命周期；
- 动态库卸载与线程退出顺序复杂；
- TLS 值不会自动传播到新线程；
- 禁用 TLS 的兼容选项可能改变性能而非主要业务语义。

MDC（mapped diagnostic context）等线程上下文在异步日志中还必须在前台捕获；后台 worker 的 TLS 不是发起业务线程的 TLS。

## 18.10 wall clock 与 monotonic clock

日志时间戳需要人类时间，使用 `system_clock`/real time；耗时测量应使用不会因校时倒退的 `steady_clock`。

项目中：

- `log_clock` 是 `system_clock`，用于日志事件时间；
- `stopwatch` 使用 `steady_clock`，用于 elapsed time；
- periodic worker 的等待应基于 duration/condition variable，而不是假设墙上时间永远单调。

NTP 调整、管理员改时钟、时区/DST 都可能让本地 wall time 跳变或重复。跨系统排序还需要同步误差模型，不能只按显示字符串断言因果顺序。

## 18.11 `localtime` 的线程安全封装

传统 `localtime()`/`gmtime()` 可能返回指向静态共享 `tm` 的指针。spdlog 的 Unix 路径用 `localtime_r/gmtime_r` 写入调用者提供的对象，Windows 用 `_s` 版本。

这体现可移植封装模式：公共函数返回值语义统一，平台差异收进 `details::os`。测试应覆盖时区、UTC offset 和并发调用；不要把某平台 API 名泄漏到上层 formatter。

## 18.12 时区与格式化 cache

pattern formatter 可缓存当前秒对应的 `tm`，避免同一秒每条日志都转换日历时间。正确性问题包括：

- local 与 UTC 模式；
- 秒边界更新；
- DST/时区改变；
- `%z` 平台支持；
- formatter 实例是否被并发共享。

每个 sink 独占 formatter 且 base sink 加锁，简化了 cached state 的并发安全。

## 18.13 signal 安全边界

signal handler 可能在任意指令点打断线程。mutex 可能已经被同一线程持有，malloc/stdio/fmt 内部状态可能不一致。因此普通 spdlog API 不适合 signal handler。

崩溃处理设计可分：

- handler 只用 async-signal-safe 操作写极小固定信息到预先打开 fd；
- 设置标志/写 self-pipe 通知正常线程处理；
- 由外部 supervisor/core dump/崩溃采集器完成复杂工作。

`std::atomic` 也不是自动 signal-safe；需看是否 lock-free及平台契约。不要在 handler 中调用错误 handler 再递归进入 logger。

## 18.14 syslog 的进程级接口

`syslog_sink` 调用 `openlog/syslog/closelog`，并把 spdlog levels 映射到 syslog priorities。源码特意持有 `ident_` string，因为实现可能保存传入指针而非复制内容，这是跨 C API 的生命周期契约。

注意 `openlog/closelog` 影响进程级 syslog 状态。多个独立 syslog sink 的 ident、构造析构可能相互影响；`_mt` sink mutex 只保护该 sink，不一定序列化所有外部 syslog 全局状态语义。

`syslog` 格式参数使用 `%.*s` 与显式长度，避免把 payload 当格式串，也能限制转换为 int 的长度。永远不要写 `syslog(priority, user_payload)`，否则 payload 中 `%` 会成为格式指令。

## 18.15 systemd journal 是结构化接口

`systemd_sink` 不只发送 MESSAGE，还可发送 PRIORITY、TID、SYSLOG_IDENTIFIER 和 source location 字段。结构化日志让查询不必从一行文本正则解析所有信息。

构建时 tests 通过 pkg-config 检查 `libsystemd`，只有依赖存在才加入 systemd tests。这是可选平台能力：

- 公共核心不能无条件依赖；
- CMake 探测而不是猜路径；
- 条件编译的路径仍需 CI/对应平台测试；
- 没装依赖时“跳过相关测试”应在配置输出中可见。

## 18.16 daemon/服务中的日志生命周期

一个长期服务通常按顺序：

1. 解析配置、建立最小 fallback 错误通道；
2. 初始化 sinks/thread pool；
3. 启动业务线程；
4. 接收 stop signal，由正常控制流停止新请求；
5. join 业务线程；
6. flush/shutdown 日志；
7. 退出。

如果先销毁 thread pool，再让业务线程记录退出信息，会报 pool 不存在。若 shutdown 等待而业务线程仍无限产生日志，也可能卡住。画出启动与关闭的逆序依赖图。

## 18.17 可移植代码的三层

```text
公共语义层：logger/sink API
平台抽象层：details::os、tcp/udp client selection
平台 API 层：POSIX、Win32、systemd、Android 等
```

好的抽象不只是统一函数名，还统一返回/错误/所有权语义。无法统一的能力应通过 option/feature test 明确暴露，不要静默做看似相同但保证不同的行为。

## 18.18 系统实验

### 文件描述符实验

```bash
strace -f -e trace=openat,close,write,fsync,fcntl \
  ./build/learn-debug/example/example
```

另一个终端可用：

```bash
lsof -p <PID>
ls -l /proc/<PID>/fd
```

只观察自己启动且有权限的进程。

### 时钟实验

同时记录 system_clock 时间戳与 steady_clock elapsed。说明为什么两者不能互换；不要实际修改共享机器系统时间。

### 多进程文件实验

启动两个进程写同一路径，观察交错/轮转风险。实验只用临时目录，不对生产日志做测试。然后改成每 PID 一个文件或单独接收 agent，比较模型。

## 18.19 本章掌握检查

- [ ] 能区分 fd、open-file description 和 `FILE*`。
- [ ] 能解释外层 sink lock 与 unlocked fwrite 的前提。
- [ ] 能说明 `_mt` 为何不解决跨进程写。
- [ ] 能分析一次多文件轮转中途失败的状态。
- [ ] 能解释 CLOEXEC、fork 后 mutex 与 signal handler 限制。
- [ ] 能区分 wall clock 与 monotonic clock。
- [ ] 能说明 syslog ident 的指针生命周期为何要持有 string。
- [ ] 能为 daemon 画出安全关闭顺序。

下一章：[19 数据结构与算法](19-data-structures-algorithms.md)。
