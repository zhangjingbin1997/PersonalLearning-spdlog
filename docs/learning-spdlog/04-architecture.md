# 04：架构与设计取舍

“架构”不是背设计模式名称，而是回答：哪些变化被隔离了、依赖指向哪里、添加功能要改多少已有代码、代价是什么。本章从 spdlog 的职责边界学习这些判断。

## 4.1 核心组件职责

| 组件 | 负责 | 不负责 |
|---|---|---|
| 公共 API | 提供易用入口 | 具体输出、线程同步 |
| `logger` | 级别过滤、消息参数格式化、分发、flush 策略 | 文件轮转、终端着色 |
| `sink` | 定义输出目的地协议与自己的级别 | 管理所有 logger |
| `base_sink<Mutex>` | 锁、formatter 所有权、派生调用骨架 | 决定具体写到哪里 |
| 具体 sink | 写文件/终端/网络等 | 全局注册 |
| `formatter` | 将 `log_msg` 按 pattern 变成最终字符 | 把字符写到设备 |
| `registry` | 按名管理 logger、默认 logger、全局配置 | 单条日志写入细节 |
| factory | 组装 sink + logger 并初始化 | 长期保存所有对象 |
| thread pool | 异步排队和后台消费 | 决定日志具体格式 |

一个类的“不负责什么”往往比“负责什么”更能看出边界。

## 4.2 组合优先：logger 拥有一组 sink

spdlog 没有创造 `ConsoleLogger`、`FileLogger`、`ConsoleAndFileLogger` 的继承爆炸。`logger` 组合 `vector<sink_ptr>`：

```text
logger
 ├── stdout_color_sink
 ├── basic_file_sink
 └── callback_sink
```

要同时输出到三个地方，只需组装三个对象。输出类型数增加时，logger 类数量不跟着做笛卡尔积增长。

判断是否该组合：如果关系是“有一个/多个”（logger has sinks），通常先考虑组合；如果确实满足可替换的“是一个”（basic file sink is a sink），接口继承才合理。

## 4.3 运行时多态与编译期多态各司其职

项目同时使用两类多态：

- `sink`/`formatter` 的虚函数：运行时选择行为，允许一个容器放多种 sink，也便于第三方扩展；
- `base_sink<Mutex>`、factory 模板、格式参数模板：编译期生成具体实现，避免无意义的运行时分支并提供类型检查。

选择不是“模板一定快”或“虚函数一定灵活”。要看变化发生在编译时还是运行时：

- 使用者运行时自由拼接多个 sink → 虚接口合适；
- `_mt/_st` 的锁类型在编译时确定 → 模板合适；
- `info("{}", value)` 的参数类型在调用处已知 → 模板合适。

代价也真实存在：模板增加编译时间与错误信息复杂度；虚调用增加间接跳转并要求稳定的对象生命周期。

## 4.4 Strategy：formatter 是可替换策略

sink 知道“何时写、写到哪里”，formatter 知道“写成什么样”。两者通过接口解耦：

```cpp
sink->set_pattern("[%H:%M:%S] [%l] %v");
sink->set_formatter(std::move(my_formatter));
```

更换格式化策略不要求修改 file sink。这也是单一职责原则的具体收益，而不是口号。

`clone()` 暗示策略对象可能有状态，且每个 sink 需要独立实例。接口设计不只有主操作 `format()`，还必须定义复制/所有权语义。

## 4.5 Template Method：`base_sink` 固定安全骨架

`base_sink<Mutex>::log()` 负责加锁，再调用派生类的 `sink_it_()`；派生类不能忘记公共同步步骤。这把易错的横切逻辑收进基类。

添加简单 sink 时通常只需：

```cpp
template <typename Mutex>
class my_sink final : public spdlog::sinks::base_sink<Mutex> {
protected:
    void sink_it_(const spdlog::details::log_msg &msg) override;
    void flush_() override;
};
```

`final` 表示不打算再被继承，既表达设计意图，也可能帮助优化。外部自定义 sink 依赖 `details::log_msg` 是当前扩展接口的现实形态，因此升级库时要用测试守住兼容行为。

## 4.6 Factory：隐藏正确的组装步骤

[include/spdlog/details/synchronous_factory.h](../../include/spdlog/details/synchronous_factory.h) 将创建过程集中起来：

1. `make_shared<Sink>(args...)`；
2. `make_shared<logger>(name, sink)`；
3. 交给 registry 初始化/注册；
4. 返回 logger。

`basic_logger_mt(...)`、`rotating_logger_mt(...)` 等 API 复用 factory 模板。把 `Factory` 换成 `async_factory`，同一个 sink 创建函数就可组装异步 logger。这里的价值是复用“产品创建协议”，并保证新 logger 接受全局格式、错误处理、级别等初始化。

## 4.7 Registry：集中管理与全局状态的取舍

`details::registry` 提供：

- 名字到 logger 的映射；
- 默认 logger；
- 全局 `set_level`、`set_pattern`、`flush_every`；
- thread pool 的共享所有权；
- 自动注册策略。

它让 `spdlog::get("name")` 很方便，但 registry 本质是进程级共享状态。代价包括：

- 测试之间可能互相污染，需 `drop()`/`drop_all()` 清理；
- logger 名重复需要定义错误行为；
- 初始化/销毁顺序更复杂；
- 隐式依赖不如构造参数明显。

应用程序顶层使用 registry 很自然；底层业务类若可显式接收 logger，通常更容易复用与测试。

## 4.8 Decorator 与分发 sink

查看 `dup_filter_sink` 与 `dist_sink`：

- `dup_filter_sink` 包住下游 sinks，抑制一段时间内的重复消息，可看作装饰器式增强；
- `dist_sink` 本身是 sink，同时把消息分发给多个下游 sink，形成组合树。

这说明接口的真正价值：只要遵守 `sink` 协议，组件既能作为叶子写设备，也能作为中间节点组合其他 sink。

但树形组合要留意两件事：是否形成所有权环，以及锁的获取顺序是否可能死锁。读并发组件时，对象图和锁图都要画。

## 4.9 公共 API 与 `details` 边界

目录与命名空间表达稳定性：

- `spdlog::logger`、`spdlog::sinks::*` 是使用者可见的主要 API；
- `spdlog::details::*` 是为实现服务的内部组件；
- `-inl.h` 是实现组织手段，不是另一个公共层。

工程设计中要有清晰的“可承诺表面积”。公共符号越多，兼容负担越大。不要仅因为某个 internal 类“现在很好用”就在业务代码中大面积依赖它。

## 4.10 用“变化场景”检验架构

逐个回答，答案必须指出最少改哪些类：

1. 新增一个写入内存 vector 的目标。
2. 给所有已有文件 sink 增加一种 formatter。
3. 同一条日志既写文件又发回调。
4. 把同步创建切换成异步创建。
5. 为所有注册 logger 改级别。

如果一个变化只需添加一个实现或改变组装，而不必修改核心分发代码，说明变化点被较好隔离。如果每加一种输出都要在 `logger` 写 `switch`，边界就不健康。

## 4.11 本章练习

- 画出 `logger → sink → formatter` 的对象图，分别标出组合与继承。
- 比较 `basic_file_sink`、`rotating_file_sink`，写出共享部分与各自变化部分。
- 阅读 [include/spdlog/sinks/dist_sink.h](../../include/spdlog/sinks/dist_sink.h)，解释它是叶子还是组合节点。
- 阅读 [include/spdlog/details/synchronous_factory.h](../../include/spdlog/details/synchronous_factory.h)，手写不使用 factory 的等价四步，再解释 factory 减少了什么重复。
- 找一处你认为“不完美但务实”的设计，写出收益、代价和适用上下文。不要只给模式名称。

下一章：[05 所有权、生命周期与错误处理](05-lifetime-errors.md)。
