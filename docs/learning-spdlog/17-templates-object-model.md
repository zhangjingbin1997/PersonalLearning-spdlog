# 17：模板、对象模型与 ABI——读懂 spdlog 最“像天书”的部分

本章处理初学者阅读现代 C++ 库最容易卡住的内容：模板在哪里生成代码、`T&&` 为什么有时不是右值引用、为什么要写 `this->`/`template`、SFINAE 在筛选什么、inline 如何服务 header-only，以及虚函数怎样影响二进制接口。

## 17.1 模板不是运行时“万能函数”

```cpp
template <typename Mutex>
class base_sink { /* ... */ };
```

它是生成具体类型的规则。使用：

```cpp
base_sink<std::mutex>
base_sink<details::null_mutex>
```

得到两个不同类型。它们可有不同大小、成员代码和性能；不能把一个指针直接当另一个。

编译器通常在看到使用时实例化需要的成员，因此模板定义需在翻译单元可见。这解释了模板实现常放 `.h/-inl.h`。

## 17.2 函数模板推导

```cpp
template <typename T>
void inspect(const T &value);

inspect(42);           // T 推导为 int
inspect(std::string{});// T 推导为 std::string
```

推导不是任意隐式转换搜索。不同参数位置、引用和 cv 限定影响结果。编译器错误中的 `T = ...` 是阅读实例化链的重要证据。

格式 API：

```cpp
template <typename... Args>
void info(format_string_t<Args...> fmt, Args &&...args);
```

parameter pack 让每次调用保留所有参数的静态类型，fmt 才能检查和选择 formatter。

## 17.3 forwarding reference 与引用折叠

当 `T` 由推导得到且参数恰为 `T&&`，它是 forwarding reference：

```cpp
template <typename T>
void relay(T &&value) {
    target(std::forward<T>(value));
}
```

简化规则：

- 传左值，T 推导成 `U&`，折叠后参数为 `U&`；
- 传右值，T 推导成 `U`，参数为 `U&&`。

`std::forward<T>` 恢复调用者原值类别。函数体中的命名变量 `value` 本身是左值表达式，即使它的声明类型含 `&&`，所以必须 forward 才能继续传递右值性。

`std::move` 无条件转成右值；`std::forward` 有条件保留原类别。普通非泛型局部资源转移用 move，转发模板参数用 forward。

## 17.4 factory 怎样转发构造参数

```cpp
template <typename Sink, typename... SinkArgs>
static std::shared_ptr<logger> create(std::string name, SinkArgs &&...args) {
    auto sink = std::make_shared<Sink>(std::forward<SinkArgs>(args)...);
}
```

这使 file name 左值可复制、临时配置可移动，且任意 sink 构造参数都能传入。若忘记 forward，所有命名 `args` 都按左值传递，可能导致额外 copy，甚至无法调用 move-only 参数构造函数。

完美转发并非永远完美：initializer list、overload set、bit-field、`0/NULL` 等可能无法按预期推导。遇到错误先简化参数或显式构造目标类型。

## 17.5 dependent name 为什么需要 `this->`

在类模板派生类中：

```cpp
template <typename Mutex>
class my_sink : public base_sink<Mutex> {
    void f() {
        this->formatter_->format(...);
    }
};
```

`base_sink<Mutex>` 依赖模板参数。第一阶段解析时，编译器不能假设未限定的 `formatter_` 来自这个 dependent base，因此用 `this->` 明确它在实例化时查找。

这不是 formatter 指针语义特殊，而是两阶段名字查找规则。看到模板中的 `this->`，先想到 dependent base/member lookup。

## 17.6 为什么有 `Factory::template create`

dependent scope 后的名字是否为模板，第一阶段解析并不知道：

```cpp
return Factory::template create<Sink>(...);
```

`template` 告诉解析器 `create<` 的 `<` 是模板参数列表开头，不是小于运算符。类似地，依赖类型名常需：

```cpp
typename std::vector<T>::size_type index;
```

`typename` 告诉编译器 dependent name 是类型。把它们看作帮助 parser 的消歧标记。

## 17.7 SFINAE：替换失败不立即报错

logger 有 overload 处理不能转成格式字符串的普通对象。核心形式：

```cpp
template <class T,
          typename std::enable_if<!condition<T>::value, int>::type = 0>
void log(..., const T &msg);
```

若把推导出的 T 替进声明时 `enable_if` 没有 `type`，该候选从 overload set 移除，而不是立刻让整个编译失败。这叫 substitution failure is not an error。

用途是约束 overload，避免格式字符串 overload 与普通对象 overload 歧义。现代 C++20 可用 concepts/requires 表达得更清楚，但项目最低 C++11，需兼容 SFINAE。

阅读 SFINAE 错误：先找最终调用有哪些 candidate、每个为什么不匹配；不要从标准库内部最后一行开始。

## 17.8 overload resolution 的思维顺序

调用 `logger.info(x)` 时概念上：

1. 收集名字可见的 overload/template；
2. 模板参数推导；
3. SFINAE/约束删除不合法候选；
4. 比较隐式转换序列；
5. 选择唯一最佳候选，否则报无匹配/歧义。

调试方法：

- 把复杂表达式存到显式类型变量；
- 暂时只调用 `logger.log(level, ...)`；
- 用 `static_assert(std::is_same<...>::value, ...)` 检查推导；
- 看错误中 first user-code location 和 candidate notes。

## 17.9 `inline` 的真正作用

`inline` 最重要的语言作用不是“强迫优化”，而是允许满足规则的同一定义出现在多个翻译单元，由链接规则合并。

header-only 模式中 `SPDLOG_INLINE` 展开为 `inline`；compiled 模式中它可能为空，由 `src/*.cpp` 集中生成外部符号。

优化器是否内联调用由成本模型、优化级别、LTO 等决定，即使函数没有 inline 关键字也可能内联；标记 inline 也不保证机器指令被展开。

## 17.10 ODR 与头文件定义

One Definition Rule 的实用结论：

- 普通非 inline 外部函数不要直接定义在被多个 `.cpp` 包含的头文件；
- 类内定义的成员隐式 inline；
- template 定义通常放头文件；
- inline/template 的多处定义必须等价；
- anonymous namespace/static 可给每个翻译单元独立内部实体，但不要滥用掩盖设计问题。

宏在不同翻译单元取值不一致，可能让同一 inline 定义变得不等价，引发难诊断 ODR/ABI 问题。consumer 必须一致使用 `SPDLOG_USE_STD_FORMAT`、异常和 compiled/shared 相关宏。

## 17.11 条件编译塑造 API 和 ABI

`common.h` 根据宏定义：

- `SPDLOG_API`：导出/导入/visibility；
- `SPDLOG_INLINE`：header-only 或 compiled；
- `memory_buf_t`：`std::string` 或 fmt memory buffer；
- `format_string_t`：std::format 或 fmt 类型；
- `level_t`：atomic 或 null atomic。

宏不是运行时开关，它在预处理阶段改变每个翻译单元看到的声明/定义。头文件和链接库若由不同宏构建，类型布局、函数签名或符号可能不一致。

CMake 把关键宏挂到 target 的 PUBLIC/INTERFACE usage requirements，正是为了让 consumer 一致。

## 17.12 特殊成员函数与 Rule of Five/Zero

特殊成员：析构、copy constructor、copy assignment、move constructor、move assignment。手写其中一部分会影响其余成员是否隐式生成。

`async_msg` 明确删除 copy、默认 move，表达队列消息只能转移：

```cpp
async_msg(const async_msg &) = delete;
async_msg(async_msg &&) = default;
```

`log_msg_buffer` 手写 copy/move，因为内部 views 必须重新指向目标 buffer。它不是为“性能炫技”，而是维护自指向不变量。

若成员都是 string/vector/unique_ptr 等正确资源类型，优先 Rule of Zero。只有语义不同于成员默认组合时才手写五个成员，并为每个写测试。

## 17.13 `noexcept` 为什么影响容器

vector 扩容需要把旧元素迁到新存储。若 move constructor 可能抛，而 copy 可用，vector 为保持 strong guarantee 可能选择 copy。标记真实不抛的 move 为 `noexcept` 有助于容器选择高效安全路径。

但错误的 noexcept 更糟：函数实际抛异常时程序调用 `std::terminate`。只有能证明所有操作不抛，才承诺 noexcept。

项目用 `SPDLOG_NOEXCEPT` 兼容旧编译器；阅读时把它视作条件化的 `noexcept`。

## 17.14 虚函数、vptr 与对象布局

含虚函数的多态对象通常含隐藏 vptr，指向该动态类型的 vtable。调用：

```cpp
sink_ptr p = std::make_shared<basic_file_sink_mt>(...);
p->log(msg);
```

通过 vtable 找到派生实现。C++ 标准规定行为，不规定某个唯一 vtable 布局；布局是 ABI 实现细节。

可观察：

```bash
nm -C build/learn-debug/libspdlogd.a | \
  rg 'vtable for spdlog::sinks|typeinfo for spdlog::sinks'
```

给公开多态类增加/重排虚函数、改变基类或数据成员，可能破坏已编译 consumer 的 ABI，即使源码重新编译可通过。

## 17.15 virtual destructor 与删除路径

若通过 `sink*` 删除实际 `basic_file_sink`，基类析构必须 virtual，才能先析构派生资源再析构基类。接口基类通常写：

```cpp
virtual ~sink() = default;
```

如果类不用于多态删除，不要为了“以后也许有用”随意加 virtual；它改变对象模型和 ABI。设计公共基类时要明确用途。

## 17.16 ABI 不只包括函数名

二进制兼容还受：

- name mangling 与 calling convention；
- class size/alignment/member offset；
- vtable/typeinfo；
- exception runtime；
- 标准库 ABI；
- template/inline 在 consumer 中生成的代码；
- 编译宏、Debug iterator、运行库选项；
- C++ 标准库类型出现在 public signature。

header-only 库减少“找不到库符号”问题，却不消除 ODR、编译宏和标准库 ABI 风险。

## 17.17 编译期格式检查

`format_string_t<Args...>` 把格式串类型和 Args 关联，使字面量格式可尽早验证。运行时动态格式串需明确包装为 runtime format；两者的安全/灵活性不同。

```cpp
spdlog::info("value={}", 42); // 类型与占位符可编译期检查
```

错误信息可能经过 fmt 模板栈很长。定位第一处用户调用、缩短格式串、逐个加入参数，是最有效的二分方法。

## 17.18 模板膨胀与编译成本

每种 Args 组合、sink mutex 类型、factory 类型都可能产生实例。优化器/链接器能合并或消除一部分，但源代码解析和实例化成本仍存在。

工程取舍：

- 对外模板提供类型安全和零额外抽象；
- 内部尽快转入非模板共同路径（例如构造 `log_msg` 后进入 `log_it_`）；
- compiled 模式集中非模板实现；
- 避免在模板错误路径中引入无关依赖；
- 用构建时间数据决定是否做显式实例化/PImpl，而非凭感觉。

## 17.19 模板错误阅读练习

故意写三类错误：

```cpp
spdlog::info("{:d}", std::string("x")); // 格式类型不匹配

struct unformattable {};
spdlog::info("{}", unformattable{});     // 没有 formatter

auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>();
// 缺少构造参数
```

对每个错误记录：

1. 第一处自己代码位置；
2. 编译器列出的候选/constraint；
3. 推导出的 Args/T；
4. 最短修复；
5. 是否应该通过修改调用者、增加 formatter，还是修改 API。

## 17.20 本章掌握检查

- [ ] 能说明模板“定义可见”与实例化的关系。
- [ ] 能区分 move 和 forward。
- [ ] 能解释 dependent base 中 `this->`、dependent template 前的 `template`。
- [ ] 能用候选集思维读 SFINAE 错误。
- [ ] 能解释 inline 与机器码内联的区别。
- [ ] 能列出宏不一致造成 ODR/ABI 风险的路径。
- [ ] 能说明 log_msg_buffer 为何不能 Rule of Zero。
- [ ] 能从 `nm -C` 识别模板实例和 vtable。

下一章：[18 Unix 系统编程与可移植性](18-unix-systems.md)。
