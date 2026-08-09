# 10：渐进式综合项目

这章把知识变成工程能力。不要一次完成所有项目；每个里程碑都遵循“先写可观察行为和测试，再做最小实现，最后全量回归”。建议把实验放在学习分支的 `tutorial_work/`，不要修改 `include/spdlog/fmt/bundled/`。

## 项目 A：为 spdlog 写一个内存收集 sink

目标：理解继承、模板、锁、formatter、所有权和测试。

### A1. 需求先行

实现 `collecting_sink_mt`/`collecting_sink_st`：

- 收集 formatter 处理后的完整字符串；
- `messages()` 返回一份快照，调用者不能修改内部 vector；
- `clear()` 清空；
- `_mt` 能被多个线程使用；
- 支持 `set_pattern()`，不重复实现 base sink 已提供的逻辑。

建议文件：

```text
tutorial_work/collecting_sink.h
tutorial_work/test_collecting_sink.cpp
```

### A2. 从骨架开始

```cpp
#pragma once

#include <mutex>
#include <string>
#include <vector>

#include <spdlog/sinks/base_sink.h>
#include <spdlog/details/null_mutex.h>

template <typename Mutex>
class collecting_sink final : public spdlog::sinks::base_sink<Mutex> {
public:
    std::vector<std::string> messages() {
        std::lock_guard<Mutex> lock(this->mutex_);
        return messages_; // 快照拥有自己的字符内存
    }

    void clear() {
        std::lock_guard<Mutex> lock(this->mutex_);
        messages_.clear();
    }

protected:
    void sink_it_(const spdlog::details::log_msg &msg) override {
        spdlog::memory_buf_t formatted;
        this->formatter_->format(msg, formatted);
        messages_.emplace_back(formatted.data(), formatted.size());
    }

    void flush_() override {}

private:
    std::vector<std::string> messages_;
};

using collecting_sink_mt = collecting_sink<std::mutex>;
using collecting_sink_st = collecting_sink<spdlog::details::null_mutex>;
```

为什么 `sink_it_()` 内没有再加锁？`base_sink::log()` 已经持有同一个 mutex。重复锁普通 `std::mutex` 会死锁。为什么 `messages()` 要自己加锁？它不是从 `base_sink::log()` 进入的公共读取路径。

### A3. 测试顺序

至少写这些 case：

1. 一条消息被收集，内容含 payload；
2. 设置 pattern 为 `%v` 后结果恰为 payload + 平台 EOL（以实际 formatter 行为为准）；
3. logger 级别过滤后不收集；
4. `clear()` 后为空；
5. 4 个线程各写 N 条，最终数量为 `4 * N`；
6. 拿到 snapshot 后 clear，snapshot 仍有效，证明返回值拥有数据。

先把测试接入一个小 CMake target，再考虑把文件放进库公共目录。实验性代码与产品 API 的门槛不应相同。

### A4. 设计复盘

回答：

- 若 `messages()` 返回 `const vector<string>&`，调用者读取期间另一个线程写入会怎样？
- 复制 snapshot 的成本是否可接受？能否用 callback/visitor 在锁内读取？它又有什么死锁/阻塞风险？
- `collecting_sink` 应属于测试工具还是公共 API？依据是什么？

## 项目 B：实现 mini-spdlog（不要调用 spdlog 核心）

目标：亲手实现一次职责分离，而不是只会识别现成代码。

### B1. 第一阶段：最小同步版本

只支持 C++17，暂不做模板格式化。定义：

```cpp
enum class level { debug, info, warn, error, off };

struct record {
    level lvl;
    std::chrono::system_clock::time_point time;
    std::thread::id thread_id;
    std::string logger_name;
    std::string payload; // 先拥有数据，降低第一版生命周期难度
};
```

接口：

```cpp
class formatter {
public:
    virtual ~formatter() = default;
    virtual std::string format(const record &) const = 0;
    virtual std::unique_ptr<formatter> clone() const = 0;
};

class sink {
public:
    virtual ~sink() = default;
    virtual void log(const record &) = 0;
    virtual void flush() = 0;
};
```

实现 `logger`、`console_sink`、`memory_sink`。logger 组合 `vector<shared_ptr<sink>>`，先只做字符串 payload 和运行期 level 过滤。

验收：同一 logger 可输出两个 sink；每个 sink 可有独立 level/formatter；对象离开作用域无手工 `delete`。

### B2. 第二阶段：线程安全策略

仿照 `base_sink<Mutex>` 抽出公共锁逻辑，提供 `std::mutex` 与 `null_mutex` 两种别名。写多线程计数测试，再用 TSan 验证。

不要在功能正确前做性能优化。第一版用 `std::string` 深拷贝完全合理；先有正确的所有权，再用 profiling 决定是否改 view/buffer。

### B3. 第三阶段：有界异步队列

加入：

- 固定容量 queue；
- 一个 worker；
- `log/flush/terminate` 三种消息；
- `block` 和 `discard_new` 两种策略；
- 丢弃计数；
- 析构时排空并 join。

先用 `std::deque + mutex + condition_variable` 做正确版本，不必一开始写无锁队列。无锁不是异步系统的必修前提，错误的内存序比 mutex 慢一点危险得多。

验收测试：空/满、阻塞解除、丢弃统计、所有消息处理后析构、worker 中 sink 抛异常时的策略。

### B4. 第四阶段：与 spdlog 对照

逐项写设计差异报告：

| 问题 | mini-spdlog | spdlog | 为什么不同 |
|---|---|---|---|
| record 是否拥有 payload |  |  |  |
| formatter 返回 string 还是写 buffer |  |  |  |
| registry 是否存在 |  |  |  |
| overflow policies |  |  |  |
| header-only 支持 |  |  |  |

不要把不同都判为“我的版本差”。教学版优化认知负担，成熟库优化兼容性、性能和平台覆盖，目标不同。

## 项目 C：给真实仓库做一次完整小变更

目标：练习修改成熟项目的流程。候选任务任选一个：

- 给现有小组件补一个遗漏边界测试；
- 为 `collecting_sink` 做成仅供 tests 使用的 helper；
- 改进一条错误信息并测试；
- 给一个 CMake option 增加无效组合检查；
- 为某个 sink 的线程安全约束补文档与测试。

流程必须保留证据：

1. 写一句问题陈述和可复现命令；
2. 找到现有最接近的测试；
3. 新测试在修改前失败；
4. 做最小实现；
5. 跑筛选测试、全量测试、对应 Sanitizer；
6. 查看 `git diff --check` 与完整 diff；
7. 写提交信息，说明 why 而不只是 what。

不要顺手格式化整个文件或重命名无关符号。小而聚焦的 diff 更容易审查，也更容易确认测试真的覆盖了变更。

## 项目 D：交付 mini-spdlog

为项目 B 添加：

- target-based CMake；
- `mini_log::mini_log` alias；
- build/install interface include path；
- Catch2 或另一个明确版本的测试依赖；
- install/export/config/version rules；
- static/shared 构建；
- 一个外部 consumer；
- CPack TGZ 包；
- CI 至少跑 Debug tests 与一个 sanitizer。

最终验收不能只在原 build tree 做。创建空 staging prefix 和空 consumer build，从安装包开始验证。

## 毕业答辩题

不用翻源码回答：

1. `spdlog::info("x={}", x)` 经过哪些主要函数和对象？
2. 为什么同步 `log_msg` 可借用 payload，异步 `async_msg` 不行？
3. `_mt` 的锁在哪一层，为什么派生 `sink_it_()` 不重复加？
4. logger、sink、formatter、pool 分别用什么所有权，为什么？
5. `PUBLIC`、`PRIVATE`、`INTERFACE` 怎样影响 consumer？
6. CTest、Catch2、ASan、TSan、benchmark 各能证明什么、不能证明什么？
7. 一个 CMake 库从源码到被独立 consumer 使用，需要哪些安装元数据？
8. 队列满时三种策略如何影响可靠性和业务延迟？

如果其中某题只能背一句定义，回到对应章节做一次小实验；能用运行结果和源码符号作证，才是真正掌握。
