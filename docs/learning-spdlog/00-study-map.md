# 00：学习方法、环境与仓库地图

本章目标不是学语法，而是建立一套不会迷路的工作方式。完成后，你应能回答：“源码在哪里、产物在哪里、从哪个文件开始读、如何找到一个符号”。

## 0.1 先确认你站在哪里

以下命令都从仓库根目录执行：

```bash
pwd
git branch --show-current
git status --short
cmake --version
c++ --version
```

`pwd` 应指向本仓库；当前源码要求至少 C++11。教程优先使用 GCC 或 Clang。`git status --short` 没有输出表示工作区干净，不代表命令失败。

开始实验前创建学习分支：

```bash
git switch -c learn/spdlog
```

如果分支已经存在，改用 `git switch learn/spdlog`。

## 0.2 把仓库看成五个区域

```text
spdlog/
├── include/spdlog/       对外头文件，也是 header-only 实现主体
│   ├── sinks/            各种输出目的地
│   ├── details/          内部实现，不承诺稳定公共 API
│   └── fmt/bundled/      内置第三方 fmt，第一遍跳过
├── src/                  compiled-library 模式的翻译单元
├── example/              API 综合示例和一个消费 target
├── tests/                Catch2 单元测试
├── bench/                性能基准，不等同于正确性测试
├── cmake/                CMake 辅助、包配置、CPack 配置
└── CMakeLists.txt        顶层构建入口
```

这里有一个初学者容易误解的点：实现不一定都在 `.cpp`。模板必须让使用处看到定义，而 spdlog 又支持 header-only，所以大量实现放在 `*-inl.h` 中。`src/*.cpp` 会在 compiled 模式下包含这些实现，并配合宏生成库中的符号。

## 0.3 源码树与构建树

`cmake -S . -B build/learn-debug` 中：

- `-S .` 指源代码目录（source tree）；
- `-B build/learn-debug` 指生成产物的目录（build tree）；
- CMake cache、Makefile/Ninja 文件、目标文件和可执行程序都进构建树。

不要把“删除源码”和“清理构建”混为一谈。构建配置混乱时，新建另一个构建目录通常比改缓存更容易，也更安全。除非你明确知道目标，不要执行宽泛的递归删除命令。

## 0.4 用搜索代替肉眼翻目录

本教程使用 ripgrep：

```bash
# 找文件
rg --files include/spdlog | rg 'logger|sink'

# 找类型定义
rg -n 'class .*logger|class .*sink' include/spdlog

# 找调用和定义
rg -n 'sink_it_' include src tests

# 只看 CMake 中创建的 target
rg -n 'add_library|add_executable|add_test' --glob 'CMakeLists.txt'
```

搜索顺序建议是“公共入口 → 声明 → 实现 → 测试”：

```text
spdlog::info
  ↓ 在 spdlog.h 找公共 API
logger::info
  ↓ 在 logger.h 找声明/模板
logger::sink_it_
  ↓ 在 logger-inl.h 找实现
TEST_CASE(...)
  ↓ 在 tests/ 找预期行为
```

测试经常是最准确的可执行文档。注释告诉你作者想做什么，测试告诉你仓库实际保证什么。

## 0.5 一次只回答一个问题

不要用“我要读懂 spdlog”作为一次阅读目标。换成可以验证的小问题：

- `spdlog::info` 最终调用哪个 logger？
- 一个 logger 能有几个 sink？
- 消息格式化发生几次，在哪两层？
- `_mt` 的锁放在哪里？
- 异步模式为什么不能只保存 `string_view`？
- `spdlog::spdlog` 这个名字怎样传到使用方？

每次阅读把结果写成三栏：

| 我的问题 | 证据（文件 + 符号） | 我的结论 |
|---|---|---|
| `_mt` 在哪加锁？ | `base_sink<Mutex>::log` | 锁住每次 sink 的写入与格式化 |

“证据”必须具体到符号。这样源码变化后还能重新搜索验证。

## 0.6 学习节奏

适合初学者的一个节奏是每周 5 天、每天 60～90 分钟：

- 第 1 天：运行和修改例程；
- 第 2 天：补本章涉及的 C++ 语法；
- 第 3 天：追踪源码并画图；
- 第 4 天：做练习、故意制造一个错误；
- 第 5 天：修复、写测试、用自己的话复盘。

建议每个小实验都做一个小提交：

```bash
git add <明确的文件>
git commit -m "learn: add first custom sink experiment"
```

小提交不是为了“好看”，而是为了能比较、回退、复现实验。

## 0.7 本章练习

1. 用一条 `rg` 命令找到 `logger` 类的声明和实现文件。
2. 找到创建 `example` target 的 CMake 命令。
3. 找到版本号的唯一源码，并解释 CMake 如何读取它。
4. 在纸上画出上述五个目录的职责，不看文档复述。

检查点：第 3 题的版本源在 `include/spdlog/version.h`，`cmake/utils.cmake` 的 `spdlog_extract_version()` 用正则读取它。这里体现了“单一事实来源”：版本不应散落在多个文件中手工同步。

下一章：[01 第一次构建：从源文件到可执行程序](01-first-build.md)。
