# 02：从 C 跨到本项目需要的 C++

你不需要先学完整本 C++ 教科书再读 spdlog。本章只建立阅读本项目所需的“最小语法地图”，每个概念都对应一处真实代码。

## 2.1 命名空间：解决大型项目的重名

C 常靠前缀避免冲突，例如 `spdlog_logger_create`。C++ 可以把名字放进命名空间：

```cpp
spdlog::logger
spdlog::sinks::sink
spdlog::details::thread_pool
```

`::` 表示作用域。项目使用 `SPDLOG_NAMESPACE_BEGIN/END` 宏是为了支持可配置的 inline namespace；阅读时先把它当成 `namespace spdlog { ... }`。

工程代码中避免在头文件写 `using namespace spdlog;`，因为它会污染所有包含者的名字查找。

## 2.2 类、构造函数与 RAII

C 中常把数据结构和操作函数分开：

```c
struct file_handle { FILE *fp; };
int file_open(struct file_handle *h, const char *name);
void file_close(struct file_handle *h);
```

C++ 类把状态与约束放在一起，并让构造/析构管理资源：

```cpp
class file_owner {
public:
    explicit file_owner(const char *name) : fp_(std::fopen(name, "w")) {}
    ~file_owner() { if (fp_) std::fclose(fp_); }

private:
    FILE *fp_{};
};
```

对象离开作用域时自动析构，这叫 RAII（资源获取即初始化）。spdlog 的 `details::file_helper`、`std::lock_guard`、`std::unique_ptr`、`std::thread` 都依赖这个思想。RAII 不是“面向对象装饰”，而是 C++ 中控制资源生命周期的核心工具。

阅读练习：打开 [include/spdlog/details/file_helper.h](../../include/spdlog/details/file_helper.h)，找构造、析构、`open()`、`close()`，列出它维护的资源和不变量。

## 2.3 引用、const 与值传递

常见参数形式：

```cpp
void f(std::string value);              // 拥有一份值，可移动/复制
void g(const std::string &value);       // 只借用，不复制，不修改
void h(std::string &value);             // 借用，可修改调用者对象
void p(const char *value);              // C 指针，可能为空，边界不自带
```

例如 sink API 使用：

```cpp
virtual void log(const details::log_msg &msg) = 0;
```

它表示 sink 在这次调用期间只读借用消息。`const` 不仅防误改，还把接口意图写进类型。

一个实用判断：先问“函数需要拥有它吗？”需要拥有就按值接收并移动；只在调用期间看就用 `const &` 或 view；需要修改调用者才用非 const 引用。

## 2.4 `std::string` 与 `string_view`

`std::string` 拥有字符内存；`string_view` 只保存地址和长度，不拥有字符。项目的 `string_view_t` 可能映射到 fmt 或标准库的 view。

```text
std::string:      [对象] ─拥有→ [h e l l o \0]
string_view:      [地址, 长度] ─借用→ [h e l l o]
```

view 复制便宜，但原字符一旦销毁或移动，view 可能悬空。同步路径中的 `log_msg::payload` 是 view，因为消息在格式缓冲区仍存活时立即传过 sinks；异步路径必须把字符复制进 `log_msg_buffer`。第 5、6 章会深入分析。

## 2.5 继承、虚函数与接口

[include/spdlog/sinks/sink.h](../../include/spdlog/sinks/sink.h) 是一个抽象接口：

```cpp
class sink {
public:
    virtual ~sink() = default;
    virtual void log(const details::log_msg &msg) = 0;
    virtual void flush() = 0;
    // ...
};
```

`= 0` 是纯虚函数，意味着基类只规定协议，不能直接实例化。具体 file sink、console sink 等通过重写实现不同输出。`virtual` 允许通过 `sink*`/`shared_ptr<sink>` 调用实际派生对象的方法，这叫运行时多态。

析构函数也必须是 virtual，否则通过基类指针销毁派生对象会产生未定义行为或资源泄漏。

## 2.6 模板：把类型变成参数

`base_sink` 的互斥类型是模板参数：

```cpp
template <typename Mutex>
class base_sink : public sink {
    Mutex mutex_;
};

using basic_file_sink_mt = basic_file_sink<std::mutex>;
using basic_file_sink_st = basic_file_sink<details::null_mutex>;
```

这不是运行时 `if (thread_safe)`，而是在编译期生成两种具体类型。`_mt` 使用真实锁，适合多线程；`_st` 使用空锁以减少开销，只能在有外部同步或单线程环境使用。

格式接口还使用可变参数模板和完美转发：

```cpp
template <typename... Args>
void info(format_string_t<Args...> fmt, Args &&...args) {
    log(level::info, fmt, std::forward<Args>(args)...);
}
```

第一遍只需理解：`Args...` 表示任意数量的类型；`args...` 表示对应参数；`std::forward` 尽量保留参数原本是左值还是右值。模板定义通常放头文件，因为编译器要在使用点看到完整定义并实例化。

## 2.7 智能指针与所有权

项目中三种指针角色非常清楚：

```cpp
std::unique_ptr<formatter>       // 唯一所有者；可 move，不可 copy
std::shared_ptr<sinks::sink>     // 多方共享 sink 生命周期
std::weak_ptr<thread_pool>       // 观察 shared 对象，不延长生命
```

- `unique_ptr` 适合 formatter：一个 sink 独占一个 formatter；设置时转移所有权。
- `shared_ptr` 适合 sink：一个或多个 logger 可以共享同一输出目标。
- `weak_ptr` 用于 async logger 指向 thread pool：避免所有权环；使用前 `lock()` 成临时 `shared_ptr`。

不要因为 `shared_ptr` 省事就全部共享。共享所有权会让“谁负责销毁”变模糊，还带来原子引用计数成本。

## 2.8 move、copy 与 Rule of Zero

`std::move(x)` 不执行搬运；它把 `x` 转成“允许从中取走资源”的右值，真正动作由目标类型的移动构造/赋值完成。移动后的对象仍须可析构，但内容通常不应再假设。

`logger` 的构造函数把按值取得的名字移入成员：

```cpp
explicit logger(std::string name)
    : name_(std::move(name)), sinks_() {}
```

`async_msg` 删除复制、允许移动，是因为队列消息包含资源且不希望无意复制：

```cpp
async_msg(const async_msg &) = delete;
async_msg(async_msg &&) = default;
```

优先让 `string`、`vector`、智能指针等成员自己管理资源，类通常无需手写析构/复制/移动，这叫 Rule of Zero。只有语义确实特殊时才定制。

## 2.9 enum class、auto、lambda 与 chrono

项目还频繁使用：

```cpp
enum class async_msg_type { log, flush, terminate }; // 强类型枚举
auto logger = spdlog::default_logger();              // 由右侧推导类型
auto callback = [](const auto &msg) { /* ... */ };   // 可调用对象
std::chrono::seconds(3);                             // 带单位的时间类型
```

`enum class` 不会把枚举项泄漏进外层作用域，也不会随意转成整数。`auto` 不是动态类型；类型仍在编译期确定。lambda 常用于短小回调。`chrono` 用类型表达单位，避免“这个 3 是秒还是毫秒”。

## 2.10 异常与 `noexcept`

文件打开等失败会抛 `spdlog_ex`。构造资源对象时若抛异常，已经构造成功的局部 RAII 对象会自动析构。`noexcept` 则承诺函数不把异常传播出去，常用于移动操作和析构相关路径。

项目还可通过 `SPDLOG_NO_EXCEPTIONS` 改成失败时终止进程。先理解默认异常模式，不要在初学阶段把错误处理全部换成宏或返回码。

## 2.11 本章源码路线与练习

按顺序阅读，每次只回答括号中的问题：

1. [include/spdlog/common.h](../../include/spdlog/common.h)（别名、枚举、异常和宏怎样定义？）
2. [include/spdlog/formatter.h](../../include/spdlog/formatter.h)（为什么有 `clone()`？）
3. [include/spdlog/sinks/sink.h](../../include/spdlog/sinks/sink.h)（哪些是接口，哪些是共同状态？）
4. [include/spdlog/sinks/base_sink.h](../../include/spdlog/sinks/base_sink.h)（模板参数如何带来 `_mt/_st`？）
5. [include/spdlog/logger.h](../../include/spdlog/logger.h)（logger 拥有哪些对象？）

练习：

- 用自己的话解释 `const details::log_msg &` 的四部分：const、类型、`&`、参数名。
- 找出三处 `std::move`，分别说明源对象之后是否还被使用。
- 找出 `basic_file_sink_mt` 和 `_st` 的类型别名；说出何时绝不能用 `_st`。
- 画出 logger、两个 sink、两个 formatter 的所有权图，并标注 `unique/shared`。

下一章：[03 一条同步日志的旅行](03-sync-call-chain.md)。
