# 16：C++ 地基实验室——从“会写 C 函数”到“能推理对象”

第 2 章提供了阅读地图，本章把关键语言知识再下钻一层。目标不是记语法，而是每看到一个声明，都能回答：类型是什么、对象在哪里、谁拥有、能否为空、何时析构、复制还是移动、失败后状态怎样。

## 16.1 先纠正五个迁移误区

### 误区一：C++ 只是带 class 的 C

C++ 的资源管理、重载、模板、异常、对象生命周期和标准容器会共同影响程序语义。把 C 的 `malloc/free + init/destroy` 原样搬进 C++，容易绕开 RAII 和类型系统。

### 误区二：引用就是不能为 null 的指针

引用通常必须绑定对象且不能改绑，但语言层面和指针并非同一类型；重载解析、模板推导、生命周期延长等规则都不同。不要用 `&ref` 的机器地址实现反推全部语言语义。

### 误区三：`auto` 是动态类型

`auto` 在编译期推导，生成的程序仍是静态类型。例如：

```cpp
auto logger = spdlog::default_logger();
```

`logger` 的类型在编译期就是 `std::shared_ptr<spdlog::logger>`。

### 误区四：`std::move` 会立即移动

它只是一次类型转换，表示“这个表达式允许匹配移动重载”。最终是复制还是移动，取决于目标类型、const、可用构造函数和重载解析。

### 误区五：智能指针意味着不再考虑生命周期

智能指针让所有权可编码，但仍要选择 unique/shared/weak，避免环，并保证借用 view 不超过底层对象寿命。

## 16.2 类型、大小与转换

C/C++ 基础整数类型的宽度依平台而异。网络端口用 `uint16_t` 是在表达固定宽度；容器大小用 `size_t` 是在表达可容纳对象大小/索引。

常见风险：

```cpp
int n = -1;
std::size_t size = n; // 转成很大的无符号数
```

项目开启 `-Wconversion` 正是为了暴露这类隐式转换。需要转换时问：

1. 值域是否包含？
2. 负数怎样处理？
3. 截断是否允许？
4. 转换是业务语义还是只为消除警告？

`static_cast<size_t>(write_result)` 在 TCP client 中发生在确认 `write_result > 0` 后，因此负值不会被误转成巨大正数。转换前的分支就是证明的一部分。

有符号整数溢出是未定义行为，无符号整数按模运算。不要依赖 Debug 下“看起来回绕”的偶然结果。

## 16.3 声明拆解法

从名字向外读：

```cpp
const std::vector<sink_ptr> &sinks() const;
```

- `sinks`：成员函数；
- 后面的 `const`：承诺不通过 `this` 修改对象的逻辑状态；
- 返回 `&`：借用现有 vector，不复制；
- 前面的 `const`：调用者不能通过该引用改 vector；
- `vector<sink_ptr>`：连续容器，元素是共享 sink 指针。

对比另一个 overload：

```cpp
std::vector<sink_ptr> &sinks();
```

非 const logger 可获得可修改容器。灵活，但使用者并发修改 sinks 时必须自己满足线程安全约束。

拆解练习：

```cpp
std::unique_ptr<formatter> clone() const override;
void log(const details::log_msg &msg) override;
template <typename... Args>
void info(format_string_t<Args...> fmt, Args &&...args);
```

逐项写出返回所有权、参数借用、对象 const、virtual override 和模板参数的含义。

## 16.4 作用域、存储持续期与生命周期

三个概念不要混为一谈：

- **scope**：名字在哪段源码可见；
- **storage duration**：对象存储保持多久；
- **lifetime**：该存储中何时存在一个有效的特定类型对象。

```cpp
std::string make_name() {
    std::string local = "worker";
    return local;
}
```

`local` 名字只在函数内可见，对象在函数返回时结束；返回值通过移动/拷贝消除等规则形成调用者自己的对象。绝不能返回 `const std::string&` 指向 `local`。

`logger::log_` 的 buffer 与 `log_msg` 都是局部对象，但同步 sink 在函数返回前使用，借用有效。异步入队跨过函数边界，所以必须复制成拥有数据的 `log_msg_buffer`。

## 16.5 初始化比赋值更基础

```cpp
logger(std::string name)
    : name_(std::move(name)),
      sinks_() {}
```

成员初始化列表直接构造成员。若在函数体中写：

```cpp
logger(std::string name) {
    name_ = std::move(name);
}
```

`name_` 会先默认构造，再执行赋值。对引用、const 成员或没有默认构造的类型，甚至根本不可行。

成员实际初始化顺序由**类中声明顺序**决定，不由初始化列表书写顺序决定。依赖前一个成员初始化后一个成员时尤其要小心，并开启 reorder 警告。

## 16.6 `explicit` 与隐式构造

单参数构造函数可能参与隐式转换：

```cpp
void use_logger(logger value);
use_logger("name"); // 若允许 string -> logger 的转换，意图可能意外
```

`explicit logger(std::string name)` 禁止这种隐式路径，调用者必须明确构造。配置/资源所有者类的单参数构造通常应优先考虑 explicit。

## 16.7 const correctness

const 回答“通过这个访问路径能否修改”：

```cpp
const logger &ref = logger_obj;
ref.name();      // 可调用 const 成员
// ref.set_level(...); // 不可调用非 const 成员
```

`const` 不自动意味着线程安全。两个线程同时调用 const 成员，如果内部 `mutable` 状态或共享外部对象被修改，仍可能竞争。

指针 const 读法：

```cpp
const T *p;       // 指向 const T；p 可改绑
T *const p2 = q;  // const 指针；指向的 T 可改
const T *const p3 = q;
```

## 16.8 值、引用、指针怎样选

实用决策：

| 需求 | 常见接口 |
|---|---|
| 小值/需要一份副本 | `T value` |
| 函数只读借用且不能为空 | `const T&` |
| 函数修改调用者对象 | `T&` |
| 可选借用 | `T*` 或更明确 optional/reference wrapper |
| 接管唯一所有权 | `std::unique_ptr<T>` 或按值 T |
| 共享所有权 | `std::shared_ptr<T>` |
| 非拥有观察 shared 对象 | `std::weak_ptr<T>` |
| 借用字符/连续区间 | `string_view`/span，并写清生命周期 |

按值接收 `std::string name` 再 move 入成员是常见 sink 参数写法：左值调用者付一次 copy，右值调用者可 move，函数内部所有权清楚。

## 16.9 左值、右值和移动

可先用简化模型：

- 左值通常有稳定身份，可以取地址、之后还会使用；
- 右值通常是临时值或明确允许被“取走资源”的表达式。

```cpp
std::string a = "logger";
std::string b = a;            // copy，a 仍保持内容
std::string c = std::move(a); // move，a 有效但内容未指定
```

移动后的 `a` 可以析构、清空、重新赋值，但不要假设仍为原字符串或一定为空。

`const T&&` 通常无法调用会修改源对象的普通移动构造，因此给 const 对象 `std::move` 经常仍走 copy。不要机械给所有参数加 move。

## 16.10 类不变量与封装

类不变量是在每个公开操作边界必须成立的条件。例如 `tcp_client`：

```text
socket_ == -1 ⇔ 当前没有可用连接
若 socket_ != -1，则对象负责 close
失败关闭后必须重置为 -1
```

私有成员不是为了“隐藏代码”，而是让类能集中维护不变量。如果外部可以任意改 `socket_`，析构就无法可靠判断资源状态。

写类前先列不变量，再决定 public API。setter 不是自动良好设计；它可能允许对象进入无效组合。

## 16.11 继承与可替换性

spdlog 中 `basic_file_sink` 可通过 `sink*` 使用，因为它满足 sink 协议。好的 public inheritance 应支持这种“派生对象可替代基类对象”的关系。

```cpp
class sink {
public:
    virtual ~sink() = default;
    virtual void log(const log_msg &) = 0;
};
```

关键词：

- `virtual`：通过基类引用/指针动态分派；
- `override`：让编译器检查确实重写了基类虚函数；
- `final`：禁止继续重写/继承，收紧设计；
- 纯虚 `= 0`：使类成为抽象协议。

避免按值接收基类对象，否则可能发生 slicing，派生部分被切掉。多态对象常通过引用或智能指针传递。

## 16.12 组合、值成员与对象析构顺序

logger 组合 sinks，sink 组合 formatter/file helper。对象析构时：

1. 先执行派生析构函数体；
2. 再按声明逆序析构成员；
3. 最后析构基类。

因此成员声明顺序也表达资源依赖。若 thread 必须在 queue 之前停止，应让显式析构先 join，不能只盲信默认成员逆序。

## 16.13 标准容器不是 C 数组的简单替代

`std::vector<T>` 拥有连续元素，支持 size、迭代器和自动释放。扩容会移动/复制元素，并通常使指向旧元素的指针、引用和 iterator 失效。

`std::unordered_map<string, shared_ptr<logger>>` 用哈希按名查找；平均查找接近常数，但最坏情况、哈希成本、rehash 与 iterator 失效仍要理解。

容器线程安全的基本规则：多个线程只读同一不变容器通常可行；只要有人修改，就需要按容器/对象契约同步。registry 用 mutex 保护 map，而不是认为 unordered_map 自带并发安全。

## 16.14 iterator 与范围循环

```cpp
for (auto &sink : sinks_) {
    sink->log(msg);
}
```

`auto&` 避免复制 shared_ptr，每次循环借用 vector 元素。对比：

- `auto sink`：复制一个 shared_ptr，引用计数增减；
- `const auto& sink`：不复制且不能改这个 shared_ptr；
- `auto&&`：泛型代码中可保留值类别，普通范围循环要结合 range 类型理解。

不要在遍历 vector 时执行导致它扩容/删除当前元素的操作，除非算法明确处理 iterator 失效。

## 16.15 字符串、C 字符串和 view

```cpp
std::string owned = "abc";  // 拥有 size 个字符，可含 '\0'
const char *cstr = owned.c_str();
string_view view{owned.data(), owned.size()};
```

`c_str()` 指针在 string 被非 const 修改、移动、销毁后可能失效。C API 常依赖 `\0` 终止，view 依赖显式长度并不保证末尾有 null。

网络 send 使用 `data + size`，可发送任意字节；`strlen` 遇内嵌 null 会提前结束。选 API 时要知道协议是长度驱动还是 C 字符串驱动。

## 16.16 错误处理与强/基本保证

异常安全常分：

- no-throw：操作承诺不抛；
- strong guarantee：失败时对象保持调用前状态；
- basic guarantee：失败时对象仍有效、无泄漏，但状态可能改变；
- no guarantee：失败后不变量也不保证。

例如创建 TCP socket 后，后续 `setsockopt` 失败必须 close，RAII/cleanup 保证无 fd 泄漏。是否保留旧连接则是更强的状态语义问题。

析构函数通常不能让异常逃出，尤其在另一个异常栈展开时。spdlog 的 thread pool 析构捕获标准异常，反映了析构错误处理的现实困难；资源关闭最好设计成正常路径可显式报告、析构做最后兜底。

## 16.17 C 到 C++ 对照练习

把下面 C 风格资源改成 C++ RAII：

```c
FILE *fp = fopen(path, "wb");
if (!fp) return -1;
char *buf = malloc(n);
if (!buf) {
    fclose(fp);
    return -2;
}
/* 多个 early return */
free(buf);
fclose(fp);
```

目标不是只把 `malloc` 换成 `new`，而是：

- buffer 用 `vector<char>`/`string`；
- FILE 用带 deleter 的 unique_ptr 或专用类；
- 错误通过一致策略返回/抛出；
- 每个 early return 自动清理；
- 写测试制造打开/写入失败。

## 16.18 本章掌握检查

- [ ] 能拆解复杂函数声明中的每个 const、引用和 override。
- [ ] 能区分 scope、storage duration 和 lifetime。
- [ ] 能解释成员初始化顺序与析构逆序。
- [ ] 能给 logger/sink/client 分别写出类不变量。
- [ ] 能预测 vector 扩容后哪些引用失效。
- [ ] 能说明 move 后源对象允许做什么、不允许假设什么。
- [ ] 能为资源操作说出异常安全保证。
- [ ] 能把一段多 early-return C 代码改成无泄漏 RAII。

下一章：[17 模板、对象模型与 ABI](17-templates-object-model.md)。
