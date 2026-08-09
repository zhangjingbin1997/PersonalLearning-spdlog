# 24：C++ 抽象机——对象、生命周期与未定义行为

这一章暂时忘掉“CPU 会怎样执行”。C++ 标准先定义一台**抽象机器**：对象何时存在、表达式怎样求值、线程如何互相可见。编译器只需让一个定义良好的程序表现得像这台抽象机器；它不需要逐句翻译源码。

这正是许多 C 程序“看起来能跑”，换成优化构建、换台机器或加入线程后突然出错的根源。

## 24.1 四层现实不要混在一起

```text
源码语义       C++ 标准规定允许观察到什么
编译器 IR      优化器怎样证明和变换程序
机器指令       CPU 实际执行 load/store/branch
硬件与 OS      cache、虚拟内存、调度、系统调用
```

判断代码是否正确，先在第一层证明；汇编只能帮助解释成本，不能把未定义行为“证明成正确”。

### as-if rule

编译器可以删除、合并、重排操作，只要定义良好的程序的可观察行为不变。这叫 as-if rule。

关键限制是“定义良好的程序”。一旦程序触发未定义行为，标准已经不再约束结果，不能用“这一行在源码中更早”约束优化器。

## 24.2 值、对象、存储不是同一件事

可以用三个问题拆开理解：

- **值**：数学/逻辑信息，例如整数 42；
- **存储**：若干字节所在的位置；
- **对象**：某段存储中，在特定生命周期内存在的某种 C++ 实体。

分配内存并不总等于对象已构造；对象析构后，内存也可能仍在，但原对象已经不存在。地址相同不代表还是同一个生命周期中的对象。

```cpp
alignas(std::string) std::byte storage[sizeof(std::string)];
auto *p = new (storage) std::string("hello"); // 生命周期开始
p->~basic_string();                           // 生命周期结束
// storage 仍存在，但此处不能再把 *p 当作原 string 使用
```

初学项目通常无需手写 placement new，但必须建立这个模型，才能理解容器、allocator、variant 和对象池。

## 24.3 对象表示、对齐与 padding

对象占据若干字节，这些字节是 object representation。成员之间可能有 padding，以满足对齐要求：

```cpp
struct record {
    char tag;   // 1 byte
    int value;  // 通常要求 4-byte alignment
};
```

`sizeof(record)` 很可能是 8，而不是 5。由此得到三个工程结论：

1. 不要默认结构体可以直接作为稳定网络/磁盘格式；
2. 不要用 `memcmp` 普遍代替对象的语义相等比较；
3. ABI、字节序、padding 与版本变化都必须被序列化协议显式处理。

对 trivially copyable 类型，可以借助 `memcpy` 复制对象表示；不要把这条规则推广到 `std::string` 等管理资源的类型。

## 24.4 类型系统也约束内存访问

同一组字节不能任意伪装成无关类型读取。违反 aliasing/lifetime 规则可能是未定义行为：

```cpp
float f = 1.0f;
// 不要用 *reinterpret_cast<std::uint32_t *>(&f) 读取位模式。
```

现代 C++ 可用 `std::bit_cast`；较早标准可在满足条件时用 `memcpy`。这不是语法洁癖，而是优化器需要依据类型判断两个访问是否可能指向同一对象。

## 24.5 生命周期是 view 安全性的核心

`string_view`、`span`、引用和许多 raw pointer 都不拥有底层对象：

```cpp
std::string_view bad() {
    std::string temporary = "gone";
    return temporary; // 返回后 view 悬空
}
```

判断一个 view 是否安全，用区间包含关系：

```text
use interval(view) ⊆ lifetime(owner)
```

### 对照 spdlog 的同步路径

`logger::log_()` 创建局部格式 buffer，然后构造借用该 buffer 的 `log_msg`，并在函数返回前同步调用 sink：

```text
buffer 构造
  └─ log_msg 借用
       └─ sink 消费完毕
buffer 销毁
```

消费区间完全包含于 buffer 生命周期，所以借用成立。

### 对照异步路径

消息入队后会越过 `logger::log_()` 的返回边界。若仍只保存 view，worker 读到的就是悬空内存。因此 `async_msg` 通过 `log_msg_buffer` 复制 logger name、payload 和 source 字符串，再把 view 指向自己的 buffer。

真正的设计原则是：

> 数据一旦越过同步调用边界、线程边界或未知生命周期边界，就必须重新证明借用有效；证明不了就建立所有权。

## 24.6 temporary、reference 与返回值

常见误区是“`const&` 总能延长临时对象生命”。生命周期延长只在标准规定的特定初始化语境成立，不会沿函数返回、成员保存任意传递：

```cpp
const std::string &identity(const std::string &s) { return s; }

const std::string &r = identity(std::string("x"));
// 完整表达式结束后临时 string 被销毁，r 悬空。
```

工程规则：如果对象要被保存或异步使用，接口应明确接收/生成 owning value；如果只是调用期间借用，才用 reference/view。

## 24.7 求值顺序不等于阅读顺序

C++ 对一些子表达式规定顺序，对另一些只保证不交错或根本不指定先后。不要在同一个表达式的多个部分修改并依赖同一状态：

```cpp
f(i++, i++); // 不应依赖两个参数对应哪一个旧值
```

可读且稳妥的写法是先把状态变化拆开：

```cpp
auto first = i++;
auto second = i++;
f(first, second);
```

不同 C++ 标准版本对细节有所改进，但“不要让正确性依赖未指定顺序”始终是好规则。

## 24.8 Undefined、unspecified、implementation-defined

三者不能混淆：

| 类别 | 含义 | 例子与策略 |
|---|---|---|
| undefined behavior | 标准不再约束程序 | 越界、use-after-free、data race；必须消除 |
| unspecified behavior | 从若干合法结果选一个，不要求说明 | 某些求值次序；不要依赖具体选择 |
| implementation-defined | 实现选择并应记录 | 某些基本类型宽度；查编译器/平台文档 |

UB 最危险之处不是“随机崩溃”，而是程序可能长期貌似正确，也可能被优化成完全出乎直觉的结果。

## 24.9 Data race 为什么是 UB

粗略地说，两个线程访问同一内存位置，至少一个是写，访问不是 atomic，且两者没有 happens-before 关系，就构成 data race。

```cpp
bool ready = false;
int data = 0;

// thread A
data = 42;
ready = true;

// thread B
while (!ready) {}
use(data);
```

这不是“B 可能晚一点看到 ready”而已，而是整个程序存在 UB。编译器可以认为没有合法并发写入，缓存甚至删除循环中的 load；硬件也可能以不同顺序传播写入。

mutex 或合适的 atomic 协议不仅防止“同时写”，还建立跨线程的可见性与顺序。

## 24.10 `const` 不等于不可变，更不等于线程安全

`const` 成员函数表示不通过普通接口修改对象的逻辑可观察状态，但仍可能：

- 修改 `mutable` cache；
- 访问外部全局状态；
- 通过指针触及别的对象；
- 与另一个线程产生 data race。

线程安全是关于所有共享状态及同步协议的性质，不能从某个成员函数带 `const` 推出。

## 24.11 Atomic 不是“更小的 mutex”

atomic 同时涉及：

1. 单次原子访问不可被撕裂；
2. 对这个 atomic 的修改顺序；
3. memory order 是否把其他普通内存访问发布给另一个线程。

spdlog 中某些 level 读取只需要这个数值本身，不靠它发布别的数据，因此 relaxed ordering 可以成立。若用 atomic flag 发布一整个对象，通常就需要 release/acquire 等更强协议。

证明 relaxed 正确的方法不是“它更快”，而是明确写出：

```text
这个 atomic 只保护自己的值；
读取者不因读到该值而访问需要同步发布的其他状态。
```

## 24.12 异常也是控制流

异常会沿调用栈展开，已经构造完成的自动对象会逆序析构。这使 RAII 能统一正常与失败路径：

```text
acquire resource → construct owner
operation throws
stack unwinding → owner destructor → release resource
```

但构造了一半的对象本身不会调用析构函数，所以每个已获得资源都应立即交给已经构造完成的成员或局部 RAII 对象。

`noexcept` 是契约：若异常逃出 `noexcept` 函数，程序调用 `std::terminate`。它不是装饰，也不是“自动更快”。移动构造是否 `noexcept` 还会影响 vector 扩容时能否安全选择 move。

## 24.13 宏为什么会改变语义边界

spdlog 的 source-location 宏不只是函数别名。宏能在调用点捕获 `__FILE__`、`__LINE__` 和函数名，并能用 compile-time level 直接删除低级别日志。

这带来两个本质区别：

- 函数看到的是传入后的值；宏能看到调用点 token 和预处理配置；
- 编译期删除意味着参数表达式也不求值，和运行期过滤不同。

因此不要把有副作用的业务操作塞进日志参数：构建配置变化不应改变业务逻辑。

## 24.14 ABI：源码兼容不等于二进制兼容

调用约定、名字修饰、类布局、标准库实现、编译选项都会参与 ABI。头文件能编译，不代表一个旧二进制一定能链接或安全使用新库。

工程上要把以下内容视为一个兼容组合：

```text
compiler + standard library + architecture + compile definitions
+ exception/RTTI/runtime model + library version
```

CMake target 的价值之一，就是把 include path、definitions、link dependency 等 usage requirements 作为一个整体传播，减少人工拼错 ABI 条件。

## 24.15 用 Sanitizer 让抽象机规则显形

Sanitizer 不是证明器，但能把许多抽象机违规变成明确证据：

```bash
cmake -S . -B build-asan \
  -DSPDLOG_BUILD_TESTS=ON \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer'
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure
```

ThreadSanitizer 通常应单独构建运行：

```bash
cmake -S . -B build-tsan \
  -DSPDLOG_BUILD_TESTS=ON \
  -DCMAKE_CXX_FLAGS='-fsanitize=thread -fno-omit-frame-pointer'
```

具体支持情况取决于编译器与平台。测试通过只说明已执行路径未触发检测；它不能证明所有输入、调度和平台都正确。

## 24.16 本章检验

请不用术语堆砌，回答：

1. 为什么内存还在，原对象也可能已经不存在？
2. 为什么同步 `log_msg` 可以借用，而异步 `async_msg` 需要复制？
3. 为什么“我的机器运行正常”不能反驳 UB？
4. `const`、atomic、thread-safe 三者分别承诺什么？
5. 为什么编译期关闭日志可能让参数副作用消失？

下一章把这些规则用于真正的并发证明：[25 并发正确性](25-concurrency-correctness-proofs.md)。
