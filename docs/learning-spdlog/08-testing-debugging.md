# 08：单元测试、调试与质量工具

测试的目标不是“跑出全绿”本身，而是把设计承诺变成可重复证据。spdlog 使用 Catch2 写测试，用 CTest 统一注册/运行，并可用编译警告与 Sanitizer 检查普通断言难以发现的问题。

## 8.1 配置测试构建

单独建立构建目录：

```bash
cmake -S . -B build/learn-tests \
  -DCMAKE_BUILD_TYPE=Debug \
  -DSPDLOG_BUILD_TESTS=ON \
  -DSPDLOG_BUILD_WARNINGS=ON \
  -DSPDLOG_BUILD_EXAMPLE=OFF
cmake --build build/learn-tests --target spdlog-utests -j 2
```

`tests/CMakeLists.txt` 先查找 Catch2 3；系统没有时通过 `FetchContent` 下载固定到指定 commit 的 Catch2 3.5.0。首次配置因此可能需要网络。工程环境中可以预装依赖、使用依赖镜像/包管理器，或由 CI 缓存依赖；不要把“不稳定地下载最新版”放进可重复构建。

## 8.2 CTest 与测试程序是两层

CMake 中：

```cmake
add_executable(spdlog-utests ...)
target_link_libraries(spdlog-utests PRIVATE spdlog::spdlog Catch2::Catch2WithMain)
add_test(NAME spdlog-utests COMMAND spdlog-utests --order decl)
```

- Catch2 是 C++ 测试框架，`spdlog-utests` 自己可以筛 case、打印断言；
- CTest 是构建系统的测试调度层，知道有哪些测试 executable、工作目录、是否串行。

运行全部 CTest：

```bash
ctest --test-dir build/learn-tests --output-on-failure
```

直接运行 Catch2 executable：

```bash
./build/learn-tests/tests/spdlog-utests --list-tests
./build/learn-tests/tests/spdlog-utests '[circular_q]'
./build/learn-tests/tests/spdlog-utests '[async]' -s
```

`-s` 显示成功断言，平时不必打开。CTest 当前把整个 `spdlog-utests` 注册为一个测试；Catch2 tag 才能筛选其中的 case。

## 8.3 从最小纯逻辑测试读起

先读 [tests/test_circular_q.cpp](../../tests/test_circular_q.cpp)：

```cpp
TEST_CASE("test_rolling", "[circular_q]") {
    q_type q(4);
    // arrange/act
    REQUIRE(q.front() == 2); // assert
}
```

它没有文件系统、全局 registry 和线程，失败范围小，适合理解：

- `TEST_CASE` 声明独立用例；
- `[circular_q]` 是 tag；
- `REQUIRE` 失败后终止当前 case；
- 测试名说明场景，断言说明预期。

用 Arrange–Act–Assert 整理测试：准备状态、执行一个行为、检查可观察结果。一个测试若要准备十几个不相关对象，往往说明被测接口耦合太高。

## 8.4 再读有边界的文件测试

[tests/test_file_logging.cpp](../../tests/test_file_logging.cpp) 展示：

- 为测试准备独立目录；
- 设置确定的 pattern；
- 显式 flush；
- 读取文件内容/大小验证；
- 检查轮转、截断和异常边界。

文件测试的常见不稳定来源：历史文件未清理、相对工作目录不同、未 flush、平台换行不同、并发占用。项目的 `tests/utils.*` 把这些重复操作收拢，并用平台抽象处理 EOL。

一个好测试应控制输入和外部状态。不要依赖机器当前时区、真实当前日期或上一次运行留下的文件，除非测试目标正是这些集成条件。

## 8.5 并发测试要证明不变量

[tests/test_async.cpp](../../tests/test_async.cpp) 使用 `test_sink_mt` 统计消息与 flush 次数，并人为延迟制造队列压力。重点不是“多 sleep 一会儿”，而是利用析构/join 等同步点再断言：

```cpp
{
    auto tp = ...;
    auto logger = ...;
    // post messages
} // pool 生命周期结束，worker 被 join
REQUIRE(test_sink->msg_counter() == messages);
```

固定 sleep 容易在快机器浪费时间、慢机器偶发失败。优先等待明确条件、future、latch/barrier（若语言版本允许）、join 或组件提供的完成语义。

过载测试则不要求精确丢几条，而验证关键不变量：确实少于输入量、对应 counter 大于 0。

## 8.6 新增一个测试的完整步骤

假设修复环形队列移动后的状态：

1. 先在 `tests/test_circular_q.cpp` 写一个能失败的最小 case；
2. 只构建测试 target；
3. 只运行 `[circular_q]`，确认修改前失败；
4. 修改实现；
5. 重跑筛选 case；
6. 跑全部 CTest，防止回归；
7. 用 Sanitizer 再跑相关测试。

新增独立 `.cpp` 时，还需把文件加进 `SPDLOG_UTESTS_SOURCES`。如果只是同一组件的新 case，优先放现有文件，避免没有必要的文件碎片。

测试至少覆盖：正常值、边界值、失败路径、资源/lifetime、并发（若适用）。不要只把实现逐行翻译成同构测试，那会让同一个错误同时存在于实现和测试。

## 8.7 用 GDB 调试失败 case

```bash
gdb --args ./build/learn-tests/tests/spdlog-utests '[circular_q]'
```

GDB 中：

```gdb
break spdlog::details::circular_q<unsigned long>::push_back
run
next
print head_
print tail_
print max_items_
bt
```

模板具体类型名称可能因平台不同，可先用：

```gdb
rbreak 'circular_q.*push_back'
```

常用动作：`run`、`break`、`next`、`step`、`finish`、`print`、`bt`、`continue`。调试不是从第一行漫无目的单步，而是在“状态第一次偏离预期”的边界放断点。

## 8.8 编译警告

`SPDLOG_BUILD_WARNINGS=ON` 在 GCC/Clang 下启用 `-Wall -Wextra -Wconversion -pedantic -Werror -Wfatal-errors` 等。`-Werror` 会把警告当错误，促使代码库保持干净，但升级编译器时也可能因新警告阻断构建。

处理警告时：

- 先理解它指出的类型转换、生命周期或未初始化风险；
- 不要全局关掉某类警告来隐藏一个局部问题；
- 第三方代码与项目代码可使用不同警告策略；
- 必须抑制时尽量局部，并写明编译器版本/原因。

## 8.9 ASan/UBSan

创建独立构建，避免与普通 target 混合：

```bash
cmake -S . -B build/learn-asan \
  -DCMAKE_BUILD_TYPE=Debug \
  -DSPDLOG_BUILD_TESTS=ON \
  -DSPDLOG_SANITIZE_ADDRESS=ON
cmake --build build/learn-asan --target spdlog-utests -j 2
ctest --test-dir build/learn-asan --output-on-failure
```

本项目的 address sanitizer helper 同时启用 address 与 undefined behavior 检查。它们能发现越界、use-after-free、部分未定义行为等。保留调试符号能让报告给出可读栈。

Sanitizer 不是证明“没有 bug”，只是对这次执行覆盖到的路径做动态检查。因此测试输入和边界覆盖仍然重要。

## 8.10 TSan 与互斥选项

线程检查构建：

```bash
cmake -S . -B build/learn-tsan \
  -DCMAKE_BUILD_TYPE=Debug \
  -DSPDLOG_BUILD_TESTS=ON \
  -DSPDLOG_SANITIZE_THREAD=ON
cmake --build build/learn-tsan --target spdlog-utests -j 2
ctest --test-dir build/learn-tsan --output-on-failure
```

本项目明确禁止同时打开 ASan 与 TSan，因为运行时机制通常不兼容。TSan 检查数据竞争，运行更慢，也可能受平台限制。报告中的两个冲突访问栈、对象地址和线程创建栈比最后一句摘要更重要。

## 8.11 测试、基准、静态分析各管什么

- 单元/集成测试：行为是否符合预期；
- Sanitizer：已执行路径上的内存、UB、线程问题；
- 编译警告/clang-tidy：无需运行即可发现的可疑模式；
- benchmark：性能分布与回归；
- code review：需求、设计、可维护性和工具没建模的风险。

不要用“benchmark 很快”证明它正确，也不要用“测试全绿”证明没有数据竞争。

## 8.12 本章练习

1. 只运行 `[registry]`、`[circular_q]`、`[async]` 三组测试并记录耗时差异。
2. 给 `circular_q` 添加回绕边界测试，先预测 head/tail 再断言外部行为。
3. 故意制造一个保存 `msg.payload` view 的错误，用 ASan 测试暴露后修复。
4. 为一个文件打开失败场景写 `REQUIRE_THROWS_AS`。
5. 解释为什么测试内部实现的 head/tail 往往不如测试可观察队列顺序稳定。

完成标准：你能走完“红测试 → 最小修复 → 相关测试 → 全量测试 → Sanitizer”的闭环，而不是先改代码再补一个永远为绿的测试。

下一章：[09 安装、消费与打包](09-install-package.md)。
