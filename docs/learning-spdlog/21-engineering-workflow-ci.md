# 21：专业工程工作流、CI 与发布

工程能力不仅是写出函数，还包括把问题变成可复现变更、控制影响范围、用自动化守住多平台组合，并把库可靠交给使用者。本章以仓库现有 GitHub Actions、CMake options、tests 和 package rules 为例。

## 21.1 一次变更的标准闭环

```text
问题陈述
  → 最小复现
  → 定位责任边界
  → 先写失败测试
  → 最小实现
  → 局部测试
  → 全量/工具矩阵
  → diff 审查
  → 提交说明
  → CI/发布验证
```

每一步都减少下一步的不确定性。跳过最小复现，容易修错问题；跳过失败测试，无法证明测试能捕获 bug；跳过独立 consumer，无法证明 install/export 正确。

## 21.2 问题陈述模板

```text
在什么环境/配置下：
执行什么最小步骤：
实际发生：
期望行为：
第一条错误/可观察证据：
回归版本范围（若已知）：
影响：正确性、崩溃、数据丢失、性能、兼容性？
```

避免一开始写解决方案标题，例如“给这里加 mutex”。先描述行为；根因可能是生命周期、错误所有权或 API 误用。

## 21.3 安全使用 Git 做实验

```bash
git status --short
git switch -c learn/short-topic
git diff
git diff --check
```

原则：

- 一个分支解决一个主题；
- 不覆盖/清理看不懂的已有改动；
- 编译产物留在 ignored build tree；
- 提交前逐块读 diff，不用 `git add .` 盲选；
- 不提交日志、临时数据、IDE cache；
- 小提交要能构建或清楚说明中间状态。

学习中“故意制造错误”的改动也应隔离，实验后通过明确反向 patch 恢复。

## 21.4 定位责任而非找一个能改的地方

例如“异步日志丢失”：

```text
调用层：是否 compile/runtime filtered？
logger：是否成功格式化/入队？
queue：policy、counter、容量？
worker：是否仍存活、是否处理？
sink：level、写错误、flush？
OS：磁盘/网络/权限？
shutdown：是否 drain/join？
```

逐层添加可观察证据，找到状态第一次偏离的位置。不要在最外层加重试掩盖内层明确错误。

## 21.5 测试先红为什么重要

若新测试在实现修改前已绿，可能：

- 根本没执行目标路径；
- 断言太弱；
- bug 描述错误；
- 环境没有触发条件；
- 测试链接了另一份库/旧 build。

记录修改前失败信息，再做最小修复。回归测试名应描述行为，例如“manual rotate resets cached current size”，而不是“issue 123 test”。

## 21.6 测试金字塔在库中的落地

- 纯逻辑单元：circular queue、parser helper，快且定位精确；
- 组件：logger + test sink、registry 生命周期；
- 集成：真实文件、async threads、systemd/network；
- consumer：安装后 `find_package`；
- 平台/配置矩阵：Windows wchar、std::format、exceptions 等。

不是所有行为都用端到端测试。低层不变量应有快速单元测试；系统契约再用少量集成测试。

## 21.7 当前 CI 矩阵教了什么

查看：

```bash
rg -n 'matrix:|compiler:|cppstd:|asan:|tsan:|SPDLOG_' .github/workflows
```

Linux workflow 覆盖多个 GCC/Clang、C++11/17/20、Debug/Release，并在特定项启用 ASan/TSan；macOS、Windows 有独立 workflow，Windows 还组合 generator、wchar、std::format 等选项。

矩阵不是组合越多越好。假设 10 个二值 option 全排列就是 1024 项。应按风险选择：

- 最低支持标准/编译器必须覆盖；
- 主要平台各有代表；
- 高耦合 option 组合成对测试；
- sanitizer 放在支持且合适的配置；
- 极少使用组合可定期跑；
- release/package/consumer 有独立 smoke test。

## 21.8 Debug、Release 与 sanitizer 的互补

| 配置 | 主要价值 | 不能替代 |
|---|---|---|
| Debug | 可调试、assert、低优化 | 发布优化路径、性能 |
| Release | 优化、接近交付 | 内存/竞态动态检查 |
| ASan/UBSan | 越界、UAF、部分 UB | 所有并发问题 |
| TSan | 已执行路径的数据竞争 | 业务死锁/全部时序 |
| warnings | 编译期可疑模式 | 运行期系统错误 |

至少选风险互补的组合，不能只在本机一个 Debug target 绿就交付跨平台库。

## 21.9 warnings as errors 的边界

项目在 `SPDLOG_BUILD_WARNINGS=ON` 时严格警告并可能 `-Werror`。收益是新代码不积累警告；风险是新编译器新增诊断导致旧代码失败。

策略：

- 自己项目代码严格；
- 第三方 headers 标为 SYSTEM/单独 target；
- 抑制必须局部且有理由；
- 维护最低/最高已测试编译器；
- CI 提前测试新工具链但可先 non-blocking。

警告修复不能用不安全 cast 只为让屏幕安静。

## 21.10 可重复依赖

tests 的 Catch2 与 bench 的 Google Benchmark 都固定版本/commit。固定可减少“昨天能构建今天不能”。但还需考虑：

- 首次 FetchContent 网络/证书；
- 供应链来源和校验；
- 离线 mirror/cache；
- 依赖安全更新流程；
- 系统 package 与 fetched 版本差异；
- 不在每个子项目重复下载。

CI 绿色不意味着未来从互联网重新下载必然成功。可重复构建要控制源、版本和工具链。

## 21.11 公共 API 变更审查

修改 `include/spdlog` 前问：

- 源码兼容吗？旧调用仍编译？
- ABI 兼容吗？已编译 consumer 要重编吗？
- header-only ODR/编译时间怎样？
- noexcept、所有权、线程安全契约变了吗？
- 新宏/option 是否传播给 consumer？
- 多平台实现都更新了吗？
- 文档、测试、example 是否同步？

给函数加默认参数通常源码兼容，但不自动解决 ABI/语义；给类加成员会改变 size/layout。

## 21.12 兼容性和弃用

成熟库不能轻易删除 API。常见流程：

1. 引入新 API；
2. 旧 API 标 deprecated 并给迁移路径；
3. 文档/发布说明标出版本；
4. 保留合理周期；
5. major version 再移除。

deprecated 不是永远保留；但直接静默改变旧函数语义也会伤害使用者。行为变化必须测试与说明。

## 21.13 CMake 作为公共接口

对库而言，下列也是 API：

- target 名 `spdlog::spdlog`；
- options 名与默认值；
- exported compile definitions；
- package config/version compatibility；
- installed include layout；
- static/shared target 行为。

修改 CMake 后至少测试三种上下文：top-level build、`add_subdirectory`、installed `find_package` consumer。

## 21.14 CI 失败的诊断顺序

1. 找第一个失败 job，而非只看总红叉；
2. 记录 matrix 参数（OS/compiler/std/options）；
3. 找第一条真实 error，跳过之后级联；
4. 本地尽量复现相同 configure 命令；
5. 判断代码失败、测试断言、环境/下载，还是 flaky；
6. 保存 artifact/log；
7. 修复根因，不用无条件 rerun 掩盖。

只有某平台失败往往揭示未写明的假设：路径、换行、字节序、文件锁、时区、编译器扩展。

## 21.15 flaky test 的处理

不要简单重跑直到绿。记录失败率、seed、时序、机器负载。常见根因：

- 固定 sleep；
- 共享全局 registry 未清理；
- 测试文件名冲突；
- 当前时间/时区边界；
- 无顺序保证却断言顺序；
- 线程未 join；
- 环境端口冲突。

用明确同步、唯一临时资源、可注入 clock/依赖和可重现 seed 修复。

## 21.16 code review 看什么

### Correctness

- 边界、溢出、错误返回、对象生命周期、并发不变量。

### Design

- 责任是否在正确层；公共 API 是否扩大；是否能组合而非复制分支。

### Tests

- 修改前会失败吗；覆盖失败/平台/并发；是否稳定。

### Performance

- 热路径新增分配/锁/系统调用；结论是否有数据。

### Maintainability

- 命名、注释解释 why；diff 是否夹杂无关格式化；平台分支是否对称。

review 不是只找语法错，更不是用个人风格阻塞清晰正确的改动。

## 21.17 提交信息与变更说明

好的提交信息：

```text
Fix stale rotating file size after manual rotation

Reset the cached size when rotate_now() completes so the next write does
not rotate prematurely. Add a regression test covering the second write.
```

标题说结果，正文说 why、失败机制和验证。无需逐行复述 diff。

用户可见发布说明还应包含影响、迁移、兼容性和配置要求。

## 21.18 发布前门禁

- [ ] clean build：最低/主要 toolchains；
- [ ] tests：Debug/Release 代表组合；
- [ ] sanitizer：ASan/UBSan、TSan 合适平台；
- [ ] examples；
- [ ] static/shared/header-only；
- [ ] install/export；
- [ ] 独立 consumer；
- [ ] CPack/archive 内容；
- [ ] version 与 tag/release notes 一致；
- [ ] ABI/API 变化已评估；
- [ ] license/第三方依赖元数据；
- [ ] 性能关键变更有基准。

发布包要从干净源码生成，避免本地未跟踪文件混入。

## 21.19 可观测性与失败注入

日志库本身失败也要可观察：错误 handler、overrun/discard counters、queue depth、连接失败。测试中主动注入：

- 无权限路径；
- 磁盘写失败/容量限制（安全临时环境）；
- 网络拒绝/超时；
- sink 延迟/异常；
- queue 很小；
- pool 提前销毁。

失败注入必须限定测试资源，不能破坏系统或生产数据。

## 21.20 一次完整练习

选择一个小问题，例如“custom collecting sink snapshot 在多线程下安全”：

1. 写 issue statement 和所有权/锁图；
2. 新建分支；
3. 写并发失败测试；
4. 实现最小 mutex protected snapshot；
5. 运行 tag test、全部 CTest、TSan；
6. benchmark snapshot copy 成本；
7. `git diff --check`，逐块 review；
8. 安装 consumer（若是公共 API）；
9. 写提交与限制说明。

## 21.21 本章掌握检查

- [ ] 能从问题陈述走到红测试再到回归验证。
- [ ] 能按风险设计 CI matrix，而不是全排列。
- [ ] 能区分源码 API、ABI 和 CMake package API。
- [ ] 能诊断 flaky，而非只 rerun。
- [ ] 能写聚焦、可审查的 diff 与提交说明。
- [ ] 能执行发布前 install + 独立 consumer 门禁。
- [ ] 能安全设计失败注入。

下一章：[22 分级实验手册与参考思路](22-workbook.md)。
