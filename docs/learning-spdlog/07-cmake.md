# 07：CMake——把源代码组织成可复用目标

CMake 不是编译器。它读取项目描述，发现依赖和工具链，再为 Ninja、Make、Visual Studio 等生成构建系统。现代 CMake 的核心不是“设置一堆全局变量”，而是创建 target，并把使用要求挂在 target 上。

## 7.1 三步不要混淆

```bash
# 1. 配置/生成
cmake -S . -B build/learn-debug -DCMAKE_BUILD_TYPE=Debug

# 2. 调用底层构建工具进行编译/链接
cmake --build build/learn-debug --target example -j 2

# 3. 运行产物
./build/learn-debug/example/example
```

修改普通 `.cpp` 后通常只需第 2 步。修改 `CMakeLists.txt` 后，`cmake --build` 经常会自动触发重新配置，但理解问题时显式执行第 1 步更清楚。

单配置生成器（Unix Makefiles/Ninja）通常用 `CMAKE_BUILD_TYPE`；Visual Studio/Xcode 等多配置生成器则在构建时写：

```bash
cmake --build build/learn --config Debug
```

## 7.2 从顶层文件读出项目骨架

[CMakeLists.txt](../../CMakeLists.txt) 可分成以下段落：

1. 包含辅助函数，读取版本；
2. `project(spdlog VERSION ... LANGUAGES CXX)`；
3. 定义编译标准与可配置 options；
4. 查找 Threads 等依赖；
5. 创建 compiled 与 header-only targets；
6. 添加平台宏、编译选项和链接依赖；
7. 按选项添加 example/tests/bench 子目录；
8. 定义 install、export、package。

先看骨架，再进入某一段。读 CMake 和读 C++ 一样需要控制问题范围。

## 7.3 Target 是中心

compiled target 的核心概念可简化为：

```cmake
add_library(spdlog STATIC ${SPDLOG_SRCS})
add_library(spdlog::spdlog ALIAS spdlog)

target_compile_definitions(spdlog PUBLIC SPDLOG_COMPILED_LIB)
target_include_directories(spdlog PUBLIC ...)
target_link_libraries(spdlog PUBLIC Threads::Threads)
```

- `add_library` 创建真实构建目标；
- `spdlog::spdlog` 是带 namespace 的 ALIAS，使用者名字一致且拼错时更早报错；
- include path、宏和线程库不仅用于构建 spdlog，也可能是使用者编译所需，因此带可见性。

example 只需：

```cmake
add_executable(example example.cpp)
target_link_libraries(example PRIVATE spdlog::spdlog)
```

链接 target 会沿依赖图传播使用要求，无需手写 `include_directories(...)` 或平台相关线程链接参数。

## 7.4 `PRIVATE`、`PUBLIC`、`INTERFACE`

假设 A 链接 B：

| 关键字 | A 自己使用该要求 | A 的使用者继承该要求 |
|---|---:|---:|
| `PRIVATE` | 是 | 否 |
| `PUBLIC` | 是 | 是 |
| `INTERFACE` | 否 | 是 |

例子：

- `example PRIVATE spdlog::spdlog`：example 的使用者不存在，不需继续传播；
- `spdlog PUBLIC Threads::Threads`：spdlog 自己和链接它的 consumer 都获得必要线程设置；
- `spdlog_header_only INTERFACE ...`：它没有自身编译步骤，只把要求传给 consumer。

不要机械地全部写 `PUBLIC`。暴露不必要的依赖会扩大公共接口、减慢构建并增加耦合。

## 7.5 Header-only target 为什么是 `INTERFACE`

项目创建：

```cmake
add_library(spdlog_header_only INTERFACE)
add_library(spdlog::spdlog_header_only ALIAS spdlog_header_only)
```

INTERFACE library 不生成 `.a/.so`。它是一组可传递的使用要求：include 目录、宏、C++ 特性和依赖。把 header-only 也建成 target 的好处是使用方式和 compiled target 一致。

注意 C++ 模板/inline 实现仍由 consumer 编译。INTERFACE 只表示没有独立的库编译产物。

## 7.6 Build interface 与 install interface

```cmake
target_include_directories(spdlog PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
```

`$<...>` 是 generator expression，在生成/构建上下文中求值：

- 直接从源码树构建时，头文件在仓库的 `include`；
- 安装后，consumer 应使用安装前缀下的 `include`，绝不能把开发机源码绝对路径写进包。

这正是“build tree 可用”和“install tree 可搬运”两种上下文的分离。

## 7.7 Options、cache 与条件配置

常用项目选项：

```text
SPDLOG_BUILD_SHARED       构建动态库（默认静态库）
SPDLOG_BUILD_EXAMPLE      构建例程
SPDLOG_BUILD_TESTS        compiled 模式测试
SPDLOG_BUILD_TESTS_HO     header-only 模式测试
SPDLOG_BUILD_BENCH        基准测试
SPDLOG_BUILD_WARNINGS     严格警告
SPDLOG_INSTALL            生成安装规则
SPDLOG_USE_STD_FORMAT     使用 std::format，并要求 C++20
SPDLOG_FMT_EXTERNAL       使用外部 compiled fmt
SPDLOG_NO_EXCEPTIONS      禁用异常
```

这些值保存在某个构建目录的 `CMakeCache.txt`。查看：

```bash
cmake -LA -N build/learn-debug | rg '^SPDLOG_|^CMAKE_BUILD_TYPE'
```

布尔选项可能互斥，例如外部 fmt 和 `std::format` 不应同时打开。CMake 在配置阶段用 `message(FATAL_ERROR ...)` 提前拒绝无效组合，比等到链接时出现晦涩错误更好。

## 7.8 静态库、动态库与符号宏

默认：

```bash
cmake -S . -B build/learn-static -DSPDLOG_BUILD_SHARED=OFF
cmake --build build/learn-static --target spdlog
```

动态库：

```bash
cmake -S . -B build/learn-shared -DSPDLOG_BUILD_SHARED=ON
cmake --build build/learn-shared --target spdlog
```

`SPDLOG_COMPILED_LIB` 控制实现是否按编译库模式产生；`SPDLOG_SHARED_LIB` 配合平台导出/导入属性。Windows 需要 `__declspec(dllexport/dllimport)`，类 Unix 可用 visibility 属性。库类型不是只把 `STATIC` 改成 `SHARED`，还涉及 ABI、符号可见性、运行时搜索路径和依赖传播。

可用以下命令观察产物（文件名随平台变化）：

```bash
find build/learn-static build/learn-shared -type f \
  \( -name 'libspdlog.a' -o -name 'libspdlog.so*' \)
```

## 7.9 子目录与“主项目/被嵌入项目”

顶层用 `add_subdirectory(example)`、`add_subdirectory(tests)` 组织子项目。spdlog 还判断自己是否为 top-level：

- 用户直接构建 spdlog 时，默认可以建 example/install；
- 另一个项目 `add_subdirectory(spdlog)` 嵌入它时，不应意外构建 spdlog 的全部例程和安装规则。

这体现“做一个友好的依赖”：库不能假设自己永远是整个构建世界的中心。避免随意改全局 compiler flags、输出目录和 `CMAKE_CXX_STANDARD`，否则会污染父项目。

## 7.10 版本与文件清单

版本号来自 [include/spdlog/version.h](../../include/spdlog/version.h)，[cmake/utils.cmake](../../cmake/utils.cmake) 的 `spdlog_extract_version()` 读取并传给 `project()`。

[cmake/ide.cmake](../../cmake/ide.cmake) 用 glob 收集头文件，主要为了 IDE 展示；编译实现的 `.cpp` 则明确列在 `SPDLOG_SRCS`。一般业务项目对参与编译的源码更推荐显式清单，避免新增文件后 CMake 未自动重新配置或无意把临时文件编进去。

## 7.11 给自己的小库写最小 CMake

```text
mini_log/
├── CMakeLists.txt
├── include/mini_log/logger.h
├── src/logger.cpp
└── app/main.cpp
```

```cmake
cmake_minimum_required(VERSION 3.15)
project(mini_log VERSION 0.1.0 LANGUAGES CXX)

add_library(mini_log src/logger.cpp)
add_library(mini_log::mini_log ALIAS mini_log)
target_compile_features(mini_log PUBLIC cxx_std_17)
target_include_directories(mini_log PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:include>")

add_executable(mini_log_app app/main.cpp)
target_link_libraries(mini_log_app PRIVATE mini_log::mini_log)
```

优先用 `target_compile_features` 表达需求，而不是直接拼 `-std=c++17`；CMake 会处理不同编译器语法。

## 7.12 本章练习

1. 用 `cmake --build ... --verbose -j 1` 找到 example 的 include path、宏和链接库来自哪里。
2. 分别构建 static、shared、header-only，列出三者产物差异。
3. 故意把一个必需 include directory 改成 `PRIVATE`，观察 consumer 错误，再恢复并解释传播链。
4. 解释 `spdlog::spdlog` 为什么是 ALIAS 而不是第二份库。
5. 把本章 mini library 建起来，并保证其 public header 不依赖 `src/` 私有路径。

经典教材延伸：[12 从源码到机器与操作系统](12-csapp-systems.md)会实际使用 `ar`、`nm`、`readelf` 和 `ldd` 检查这里创建的 targets 最终变成了什么。

下一章：[08 单元测试、调试与质量工具](08-testing-debugging.md)。
