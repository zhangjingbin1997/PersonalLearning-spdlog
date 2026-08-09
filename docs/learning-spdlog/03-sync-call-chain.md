# 03：一条同步日志的旅行

这一章是整套教程的主轴。我们追踪：

```cpp
spdlog::info("answer={}", 42);
```

直到字符写入终端或文件。先建立整体图，再逐层阅读；不要一上来进入 fmt 内部。

## 3.1 对象关系与调用顺序

```text
调用者
  │ spdlog::info("answer={}", 42)
  ▼
全局便捷 API ──取得──> registry 中的 default logger
                           │
                           │ logger::info/log/log_
                           │ ① logger 级别过滤
                           │ ② "answer={}" + 42 → "answer=42"
                           │ ③ 构造轻量 log_msg
                           ▼
                        logger::sink_it_
                           │ 遍历 vector<shared_ptr<sink>>
                 ┌─────────┴─────────┐
                 ▼                   ▼
             console sink        file sink
             ④ sink 级过滤       ④ sink 级过滤
             ⑤ 加锁              ⑤ 加锁
             ⑥ pattern 格式化    ⑥ pattern 格式化
             ⑦ 写终端            ⑦ 写文件
```

这里有两种“格式化”，不要混淆：

1. **消息参数格式化**：`"answer={}" + 42` 变成 payload `"answer=42"`，发生在 logger 的 `log_()`。
2. **日志模式格式化**：给 payload 加时间、级别、线程、logger 名和换行，发生在每个 sink 内持有的 formatter。

每个 sink 可以有不同 pattern，所以第二种格式化可能对同一消息执行多次。

## 3.2 第 0 站：公共便捷 API

从 [include/spdlog/spdlog.h](../../include/spdlog/spdlog.h) 搜索：

```bash
rg -n 'void info|default_logger_raw' include/spdlog/spdlog.h include/spdlog/spdlog-inl.h
```

全局 `spdlog::info` 最终把调用转给默认 logger。默认 logger 由 `details::registry` 保存。便捷 API 很短，这是好接口的常见特征：它负责给用户舒服的入口，而把主要职责交给对象。

思考：全局 API 方便，但它依赖全局状态。库代码如果需要多个独立日志配置，显式传入 `shared_ptr<logger>` 往往更容易测试和控制。

## 3.3 第 1 站：logger 先做早期过滤

在 [include/spdlog/logger.h](../../include/spdlog/logger.h) 中，`logger::info` 转给 `log(level::info, ...)`，再进入私有模板 `log_()`。

核心逻辑可以压缩为：

```cpp
if (!should_log(lvl) && !tracer_.enabled()) {
    return;
}

memory_buf_t buf;
// fmt::vformat_to(...): 把格式串和参数写入 buf
log_msg msg(loc, name_, lvl, string_view_t(buf.data(), buf.size()));
log_it_(msg, log_enabled, traceback_enabled);
```

先过滤再格式化很重要：被丢弃的 debug 日志不应支付昂贵的字符串格式化成本。`level_` 使用原子变量，因此其他线程调整级别时读取不会形成普通数据竞争。

`format_string_t<Args...>` 让 fmt 在支持条件下尽早检查格式串与参数类型。相比 `printf("%s", an_int)`，类型安全更强。

## 3.4 第 2 站：`log_msg` 是一封借来的信封

[include/spdlog/details/log_msg.h](../../include/spdlog/details/log_msg.h) 包含：

- logger 名称；
- 日志级别；
- 时间点和线程 id；
- 源码位置；
- payload；
- 颜色范围。

其中 logger 名与 payload 是 view。同步调用中，`buf` 活到 `log_()` 结束，而所有 sink 会在它结束前被调用，所以借用有效。`log_msg` 轻量、复制便宜，但不能被随意保存到未来使用。

源码中的 `details` 是一个信号：这是实现细节，项目内部可以用，外部使用者不要把稳定性建立在它上面。

## 3.5 第 3 站：一个 logger 组合多个 sink

[include/spdlog/logger-inl.h](../../include/spdlog/logger-inl.h) 的 `logger::sink_it_()`：

```cpp
for (auto &sink : sinks_) {
    if (sink->should_log(msg.level)) {
        sink->log(msg);
    }
}
```

logger 自己有级别，每个 sink 也有级别。两层过滤允许这样的配置：

- logger 接受 `debug` 以上；
- 文件 sink 保存 `debug` 以上；
- 终端 sink 只显示 `warn` 以上。

一条消息需要同时通过 logger 和目标 sink 的门槛。logger 不关心 sink 是文件、终端、回调还是网络，只依赖 `sink` 接口。这是面向接口与组合。

如果消息级别达到 `flush_level_`，logger 还会调用每个 sink 的 `flush()`。写入与 flush 不等同：stdio/iostream/操作系统可能都有缓冲。

## 3.6 第 4 站：`base_sink` 统一锁与 formatter

[include/spdlog/sinks/base_sink-inl.h](../../include/spdlog/sinks/base_sink-inl.h) 的骨架是：

```cpp
template <typename Mutex>
void base_sink<Mutex>::log(const log_msg &msg) {
    std::lock_guard<Mutex> lock(mutex_);
    sink_it_(msg);
}
```

派生 sink 不必各自重写加锁模板。`std::lock_guard` 构造时锁定、离开作用域自动解锁；即使 `sink_it_()` 抛异常，也不会忘记解锁。

注意这里体现“模板方法”式结构：公共的 `log()` 固定并发骨架，派生类只实现受保护的 `sink_it_()` 与 `flush_()`。

## 3.7 第 5 站：具体 sink 格式化并写出

[include/spdlog/sinks/basic_file_sink-inl.h](../../include/spdlog/sinks/basic_file_sink-inl.h) 的核心：

```cpp
memory_buf_t formatted;
formatter_->format(msg, formatted);
file_helper_.write(formatted);
```

formatter 接口见 [include/spdlog/formatter.h](../../include/spdlog/formatter.h)：

```cpp
virtual void format(const log_msg &, memory_buf_t &) = 0;
virtual std::unique_ptr<formatter> clone() const = 0;
```

`logger::set_formatter()` 会为前面的 sinks 调用 `clone()`，把最后一份 formatter 移给最后的 sink。这样每个 sink 独占自己的 formatter 状态，避免多个 sink 无意共享可变格式化状态和锁竞争。

最终 `file_helper` 管理 `FILE*`、目录创建、打开、重开、写入和 flush。分层的好处是 basic、rotating、daily 等文件 sink 可以复用更底层的文件行为。

## 3.8 用调试器验证，而不是只相信图

先完成 Debug 构建，然后：

```bash
gdb --args ./build/learn-debug/example/example
```

GDB 内可执行：

```gdb
break spdlog::logger::sink_it_
run
bt
print msg.level
continue
```

模板/inline 函数的断点名可能很长或尚未加载。可先：

```gdb
rbreak 'spdlog::logger::sink_it_'
rbreak 'basic_file_sink.*sink_it_'
```

`bt`（backtrace）给出的运行时调用栈，是检查阅读结论最直接的证据。Release 优化可能 inline/删除函数，因此本章使用 Debug。

## 3.9 本章练习

1. 在 `multi_sink_example()` 中让文件接收 `debug`，终端只接收 `error`，预测每条消息的去向再运行。
2. 用 GDB 在 `logger::sink_it_` 断点，记录 `sinks_.size()`。
3. 解释为什么 `log_msg` 自身不直接拥有 formatter。
4. 解释为什么 logger 级过滤之后仍需要 sink 级过滤。
5. 搜索 `SPDLOG_ACTIVE_LEVEL`，区分编译期日志剔除与这里的运行期过滤。

完成标准：你能在白纸上画出本章调用图，并准确说出两次格式化、两层过滤、锁所在的位置。

下一章：[04 架构与设计取舍](04-architecture.md)。
