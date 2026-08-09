# 09：安装、消费与打包

“在源码目录里编译成功”只完成了库作者视角的一半。真正可交付的库还要把头文件、库文件、依赖信息和版本信息安装到一个前缀，并让完全独立的 consumer 找到它。本章走完整闭环，所有安装都放在仓库构建目录，不写系统目录。

## 9.1 建立 Release 构建

```bash
cmake -S . -B build/learn-release \
  -DCMAKE_BUILD_TYPE=Release \
  -DSPDLOG_BUILD_EXAMPLE=OFF \
  -DSPDLOG_BUILD_TESTS=OFF \
  -DSPDLOG_INSTALL=ON
cmake --build build/learn-release --target spdlog -j 2
```

Release 通常开启优化并关闭大部分调试辅助。发布构建是否保留符号、是否 strip、是否使用 LTO 是后续明确的策略，不要仅凭“Release”三个字推断全部细节。

## 9.2 安装到隔离前缀

从仓库根目录执行：

```bash
cmake --install build/learn-release --prefix "$PWD/build/learn-prefix"
find build/learn-prefix -maxdepth 4 -type f | sort | sed -n '1,120p'
```

你应找到几类文件：

```text
build/learn-prefix/
├── include/spdlog/...                  公共头文件
├── <libdir>/libspdlog.a（或平台对应库）compiled 产物
├── <libdir>/cmake/spdlog/
│   ├── spdlogConfig.cmake              包入口
│   ├── spdlogConfigVersion.cmake       版本兼容判断
│   └── spdlogConfigTargets*.cmake      导入 targets
└── <libdir>/pkgconfig/*.pc             pkg-config 元数据
```

`<libdir>` 由 CMake 的 `GNUInstallDirs` 决定，在不同 Linux 发行版上可能是 `lib` 或 `lib64`。以 `cmake --install` 的实际输出为准。

`--prefix` 覆盖这一次安装目标，因此不需要管理员权限，也不会污染 `/usr/local`。学习和 CI 中优先安装到临时/staging 前缀。

## 9.3 install rules 做了什么

顶层 [CMakeLists.txt](../../CMakeLists.txt) 中：

- `install(DIRECTORY include/ ...)` 安装头文件；
- `install(TARGETS ... EXPORT spdlog ...)` 安装库并把 target 放进 export set；
- `install(EXPORT ... NAMESPACE spdlog:: ...)` 生成 consumer 可导入的 targets；
- `configure_package_config_file(...)` 生成可搬运的 config；
- `write_basic_package_version_file(... SameMajorVersion)` 生成版本检查；
- 配置并安装 `.pc` 文件。

最关键的不是“复制文件”，而是保留 target 的使用要求。consumer 导入 `spdlog::spdlog` 后才能自动得到 include path、必要宏、Threads 和外部 fmt 依赖。

## 9.4 写一个真正独立的 consumer

在仓库外或自己的学习目录创建：

```text
consumer/
├── CMakeLists.txt
└── main.cpp
```

`main.cpp`：

```cpp
#include <spdlog/spdlog.h>

int main() {
    spdlog::info("installed package works: {}", 2026);
}
```

`CMakeLists.txt`：

```cmake
cmake_minimum_required(VERSION 3.15)
project(spdlog_consumer LANGUAGES CXX)

find_package(spdlog 1 CONFIG REQUIRED)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE spdlog::spdlog)
```

假设 consumer 在 `/tmp/spdlog-consumer`，而当前仓库仍是 `/home/src/spdlog`：

```bash
cmake -S /tmp/spdlog-consumer -B /tmp/spdlog-consumer/build \
  -DCMAKE_PREFIX_PATH=/home/src/spdlog/build/learn-prefix
cmake --build /tmp/spdlog-consumer/build -j 2
/tmp/spdlog-consumer/build/consumer
```

这次 `find_package` 必须找到安装树，而不是偷偷引用源码树。可查看：

```bash
cmake --debug-find-pkg=spdlog \
  -S /tmp/spdlog-consumer \
  -B /tmp/spdlog-consumer/build-find \
  -DCMAKE_PREFIX_PATH=/home/src/spdlog/build/learn-prefix
```

`CMAKE_PREFIX_PATH` 指“前缀”，不要直接指到某个 `spdlogConfig.cmake` 文件。更专用的提示也可用 `spdlog_DIR=/.../lib/cmake/spdlog`，但前缀方式更接近正常部署。

## 9.5 测试 header-only consumer

只改链接 target：

```cmake
target_link_libraries(consumer PRIVATE spdlog::spdlog_header_only)
```

重新配置并 verbose 构建，观察：

- 不再链接 `libspdlog`；
- include path 和线程依赖仍通过 INTERFACE target 传播；
- consumer 的编译工作可能变多。

这能验证安装导出的不是一个脆弱的文件路径，而是两个完整的使用模型。

## 9.6 版本兼容

`find_package(spdlog 1 CONFIG REQUIRED)` 接受兼容的 1.x；项目生成 version file 时选择 `SameMajorVersion`。也可以要求具体版本：

```cmake
find_package(spdlog 1.17 CONFIG REQUIRED)
```

版本文件只执行规则判断，不能神奇保证 ABI。库作者仍要管理：

- 公共类布局和虚函数变化；
- inline/template 行为；
- 编译器与标准库 ABI；
- 编译宏（异常、fmt 来源、shared/static）是否一致；
- 依赖版本和导出符号。

spdlog 的 `SOVERSION` 使用 major.minor，动态库平台会据此创建 soname/链接。学习时要区分项目语义版本、包查找兼容规则和平台 ABI 标识，它们相关但不完全相同。

## 9.7 pkg-config 是另一种消费入口

安装树还生成 `spdlog.pc` 与 header-only 对应 `.pc`。可检查：

```bash
PKG_CONFIG_PATH="$PWD/build/learn-prefix/lib/pkgconfig" \
  pkg-config --modversion spdlog

PKG_CONFIG_PATH="$PWD/build/learn-prefix/lib/pkgconfig" \
  pkg-config --cflags --libs spdlog
```

pkg-config 输出传统编译 flags；CMake config package 输出结构化 imported targets。CMake 项目通常优先使用 config package，但支持 `.pc` 能服务其他构建系统。

在 `lib64` 平台上，实际目录可能是 `build/learn-prefix/lib64/pkgconfig`，以安装输出为准。

## 9.8 用 CPack 生成归档包

[cmake/spdlogCPack.cmake](../../cmake/spdlogCPack.cmake) 默认启用 TGZ 和 ZIP。构建包：

```bash
cmake --build build/learn-release --target package
find build/learn-release -maxdepth 1 -type f \
  \( -name '*.tar.gz' -o -name '*.zip' \) -print
```

也可明确选择生成器：

```bash
cpack --config build/learn-release/CPackConfig.cmake -G TGZ
```

在临时目录解包检查，而不是直接覆盖某个安装前缀：

```bash
mkdir -p /tmp/spdlog-package-check
tar -tf build/learn-release/spdlog-*.tar.gz | sed -n '1,100p'
```

包内容来自 install rules。所以“能安装到 staging prefix 并被 consumer 使用”应该先通过，再谈 CPack；否则只是在打包一组错误文件。

## 9.9 动态库交付多一层运行时问题

若 `SPDLOG_BUILD_SHARED=ON`，consumer 链接时能找到 `.so/.dll/.dylib` 不代表运行时也能找到。Linux 可检查：

```bash
ldd /tmp/spdlog-consumer/build/consumer | rg spdlog
```

常见解决方案是正确安装到系统/应用约定位置、配置 RPATH/RUNPATH、或使用平台部署机制。不要把开发机的绝对源码路径硬编码进发布产物。

Windows 还要把 DLL 放在 executable 可搜索位置，并确保导入库/导出宏匹配。动态库边界上的编译器、运行时库和配置宏必须一致。

## 9.10 本章验收清单

- [ ] 从干净 Release build 生成 static 或 shared 库。
- [ ] 安装到仓库内 staging prefix，无需管理员权限。
- [ ] 检查头文件、库、CMake config、version、targets 和 `.pc`。
- [ ] 独立 consumer 只通过 `find_package` 和 target link 成功构建。
- [ ] header-only consumer 也成功。
- [ ] CPack 归档可列出，且不含开发机源码绝对路径或构建垃圾。
- [ ] 能解释“install 成功”和“consumer 成功”为什么是两个测试。

下一章：[10 渐进式综合项目](10-projects.md)。
