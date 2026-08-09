# 01：第一次构建——从源文件到可执行程序

本章先得到一个成功结果，再拆解结果如何产生。目标是能独立完成“配置 → 编译 → 运行 → 重新编译”，并区分预处理、编译和链接。

## 1.1 配置 Debug 构建

从仓库根目录运行：

```bash
cmake -S . -B build/learn-debug \
  -DCMAKE_BUILD_TYPE=Debug \
  -DSPDLOG_BUILD_EXAMPLE=ON \
  -DSPDLOG_BUILD_TESTS=OFF
```

逐项解释：

- `cmake -S ... -B ...` 是**配置/生成**，不是编译；
- `CMAKE_BUILD_TYPE=Debug` 通常带调试信息、少优化，适合单步；
- `SPDLOG_BUILD_EXAMPLE=ON` 打开项目定义的选项；
- `-D名称=值` 写入该构建目录的 `CMakeCache.txt`。

查看而不修改缓存：

```bash
cmake -LA -N build/learn-debug | rg 'CMAKE_BUILD_TYPE|SPDLOG_BUILD_'
```

## 1.2 编译指定 target

```bash
cmake --build build/learn-debug --target example -j 2
./build/learn-debug/example/example
```

`--target example` 比“编译一切”更明确；`-j 2` 允许两个编译任务并行。初学时并行数不要太大，否则错误输出会交错。

你应看到不同级别、格式和 sink 的日志，并在运行后发现 `logs/` 下的文件。例程代码在 [example/example.cpp](../../example/example.cpp)，target 定义在 [example/CMakeLists.txt](../../example/CMakeLists.txt)。

综合例程还会尝试 UDP 等平台/网络功能；在容器或受限环境中，末尾可能出现 `Log initialization failed: error: Create Socket Failed!`。只要进程正常退出且前面的基础日志出现，这表示网络子例程受环境限制，不表示整个构建失败。运行例程生成的 `logs/` 是实验产物，不要误提交到源码变更中。

如果不确定可执行文件在哪里：

```bash
cmake --build build/learn-debug --target help | rg example
find build/learn-debug -type f -name 'example*' -perm -111
```

## 1.3 C/C++ 构建的四个概念阶段

以 `main.cpp` 为例，可以先用这个近似模型：

```text
main.cpp + 它包含的头文件
       │ 预处理：展开 #include、#define、条件编译
       ▼
   一个翻译单元
       │ 编译：语法/类型检查，生成机器码
       ▼
     main.o
       │ 链接：解析来自其他目标文件/库的符号
       ▼
   可执行程序
```

常见错误可按阶段判断：

- `No such file or directory`（出现在 `#include`）：常是 include path/文件名问题；
- `no matching function`、`does not name a type`：编译期类型或语法问题；
- `undefined reference to ...`：通常是链接时缺少实现或库；
- 程序启动后崩溃：运行期问题，调试器/Sanitizer 才是下一步。

## 1.4 compiled 与 header-only

本项目同时定义两个 CMake target：

```cmake
spdlog::spdlog              # 编译库模式
spdlog::spdlog_header_only  # 纯头文件模式
```

编译库模式将 `src/*.cpp` 编译为静态库（默认）或动态库；使用者编译更快，但最终要链接库。header-only target 是 `INTERFACE` library，本身没有 `.o`，它把 include path、宏和线程依赖传播给使用者。

在当前仓库对比两种例程：

```bash
cmake -S . -B build/learn-debug \
  -DCMAKE_BUILD_TYPE=Debug \
  -DSPDLOG_BUILD_EXAMPLE=ON \
  -DSPDLOG_BUILD_EXAMPLE_HO=ON
cmake --build build/learn-debug --target example example_header_only -j 2
```

两种程序的 API 和行为大体一致，但编译模型不同。不要把 header-only 理解为“不编译”；它只是让每个使用它的翻译单元编译头文件里的实现。

## 1.5 做一个最小消费者

先阅读下面两个文件，不急着修改仓库：

```cpp
// main.cpp
#include <spdlog/spdlog.h>

int main() {
    spdlog::info("C says printf; C++ can say value={}", 42);
}
```

```cmake
cmake_minimum_required(VERSION 3.15)
project(hello_spdlog LANGUAGES CXX)

add_executable(hello main.cpp)
target_link_libraries(hello PRIVATE spdlog::spdlog)
```

如果它作为本仓库子目录，顶层已经创建了 `spdlog::spdlog`；如果它是独立项目，需要先 `find_package(spdlog CONFIG REQUIRED)`，第 9 章会完整实践。

这里最重要的工程观念是：不要手工给每个使用者拼 `-I`、`-D`、`-l`。链接一个设计良好的 CMake target，就让它传播自己的使用要求。

## 1.6 观察增量构建

连续运行两次：

```bash
cmake --build build/learn-debug --target example --verbose -j 1
cmake --build build/learn-debug --target example --verbose -j 1
```

第二次通常几乎不编译，因为输入没有变化。然后只在学习分支中给 `example/example.cpp` 加一条日志，再构建一次，观察哪些 target 重建。

思考：修改公共头文件为什么可能导致许多 `.cpp` 重新编译？因为每个包含它的 `.cpp` 与递归展开的头文件共同构成翻译单元。这也是大型库提供 compiled 模式、前向声明和稳定接口的现实动机。

## 1.7 本章练习

1. 把例程构建类型改为 `Release`，比较构建命令和文件大小。
2. 同时生成 `example` 与 `example_header_only`，用 `cmake --build ... --verbose` 找出链接命令差异。
3. 故意把 `target_link_libraries(example PRIVATE spdlog::spdlog)` 临时注释掉，记录第一条失败信息，然后恢复。
4. 解释为什么 CMake 选项属于构建目录而不是源码目录。

完成标准：不复制历史命令，也能从一个新构建目录成功生成和运行例程；看到一段错误时，能先判断它属于配置、编译、链接还是运行阶段。

经典教材延伸：完成本章后，可先阅读 [12 章的编译、符号与 ELF 部分](12-csapp-systems.md)，把 CMake 命令连接到 CSAPP 的编译链接模型。

下一章：[02 从 C 跨到本项目需要的 C++](02-c-to-cpp.md)。
