# 20：性能工程——从“感觉很快”到可重复的证据

spdlog 强调性能，因此特别适合学习测量方法。性能工程不是把代码写得更复杂，而是定义指标、控制变量、找到瓶颈、验证优化，并确保正确性与可维护性没有退化。

## 20.1 先定义你测的是什么

常见指标：

- **调用延迟**：业务线程一次 logger 调用多久返回；
- **端到端延迟**：调用发生到消息真正到达 sink/落盘多久；
- **吞吐量**：稳定时间内处理多少消息/字节；
- **CPU time**：完成 workload 消耗多少 CPU；
- **wall time**：用户观察到的实际经过时间；
- **tail latency**：p95/p99/p99.9 等慢调用；
- **资源**：内存、队列深度、分配、系统调用、丢弃数。

异步 logger 可让调用很快返回，同时队列积压、端到端延迟变大。只报告 calls/sec 会隐藏后台未完成和丢弃。

## 20.2 写性能问题陈述

坏问题：“spdlog 快不快？”

可测问题：

```text
在 8 核 Linux、Release/GCC、4 个 producer、80-byte payload、
basic_file_sink、队列 8192、block policy 下，
业务调用 p99、端到端完成时间、CPU 与丢弃数是多少？
```

每次比较只改变一个主要因素，否则无法归因。

## 20.3 必须使用 Release，但也要记录配置

```bash
cmake -S . -B build/learn-bench \
  -DCMAKE_BUILD_TYPE=Release \
  -DSPDLOG_BUILD_BENCH=ON \
  -DSPDLOG_BUILD_EXAMPLE=OFF \
  -DSPDLOG_BUILD_TESTS=OFF
cmake --build build/learn-bench -j 2
```

bench 首次配置会查找 Google Benchmark，不存在时 FetchContent 下载固定 v1.8.4。离线环境需预装/供应依赖。

记录：compiler 版本、flags、CPU、核心数、频率策略、内核、文件系统、磁盘、虚拟化、是否 sanitizer。Debug、ASan/TSan 的结果不能代表发布性能。

## 20.4 仓库的四类 benchmark

| target | 主要观察 | 注意边界 |
|---|---|---|
| `bench` | 自定义同步/多线程吞吐 | 包含文件环境，参数手工控制 |
| `async_bench` | block/overrun async 文件吞吐 | 要检查丢弃与队列排空 |
| `latency` | Google Benchmark 下不同 logger/sink | 有些只测调用侧，不等于落盘 |
| `formatter-bench` | 单独 pattern formatter | 隔离格式化，不代表完整日志路径 |

先读 benchmark 源码确认计时区间。名字叫 latency 不保证测到你定义的端到端 latency。

## 20.5 基准必须让工作真实发生

优化器可能删除无可观察结果的计算。Google Benchmark 提供 `DoNotOptimize`、`ClobberMemory` 等工具。

formatter benchmark 每轮 clear dest、format，再 `DoNotOptimize(dest)`，防止整个输出被证明无用而删除。

日志 I/O 有外部可观察效果，一般不会全删除，但 disabled compile-time 宏可能按设计根本不生成调用。测试 compile-time filtering 时要确认参数副作用是否也消失，这正是特性的一部分。

## 20.6 warm-up、冷启动与稳态

第一次运行可能包含：

- page fault 与共享库 lazy binding；
- 文件创建、目录创建；
- DNS/连接；
- formatter/pattern 初始化；
- thread pool 创建；
- CPU 从低频升频；
- page cache 冷状态。

启动性能和稳态性能都是有效指标，但不能混在一个平均数。显式选择：要测构造/首次日志，就每轮重建；要测稳态，就 setup 后 warm-up，再计时固定操作。

## 20.7 terminal 是极慢且不稳定的 sink

终端渲染、颜色、滚动、IDE 捕获会主导结果。比较格式库/锁开销时使用 null sink 或内存 sink；比较文件输出时写独立临时文件；比较真实 console 体验时才用终端，并承认环境相关。

`/dev/null` 仍经过 file/stdio/system call 路径，不等于 `null_sink`：

- null sink 可隔离 logger/filter overhead；
- `/dev/null` 可保留格式化和 I/O API 成本，但没有真实磁盘持久化；
- 普通文件包含 page cache/文件系统；
- fsync workload 才涉及更强设备持久化语义。

## 20.8 吞吐如何骗人

如果 async 使用 `overrun_oldest`，producer 可高速覆盖队列。报告 10M calls/s，却只输出 1M 条，不是 sink 处理了 10M 条。

每次 async benchmark 同时报告：

```text
submitted
accepted/overrun/discard
sink processed
queue size at end
flush/shutdown after drain 的时间
```

block policy 的 producer throughput 更接近下游可持续能力，但还受 burst 与 queue size 影响。

## 20.9 延迟分布而非只看平均值

平均 10 微秒可能由 99 次 1 微秒和 1 次 901 微秒组成。日志经常关心业务线程偶发被磁盘/锁/调度拖住的尾延迟。

测量每次调用会引入 timer overhead；可批量、采样或先测空循环基线。报告至少：count、median/p50、p90、p99、max，并说明 timer 与采样方法。

长尾来源：queue 满导致 block、file rotation、DNS/reconnect、allocator、OS 调度、page fault、flush、频率/NUMA。

## 20.10 CPU time 与 real time

多线程 benchmark：

- CPU time 可把多个核心时间相加，可能大于 wall time；
- real time 是用户看到的完成时间；
- sleeping/blocking 时 real time 增长但 CPU 不一定忙；
- Google Benchmark 的 `UseRealTime()` 明确选择 wall time。

比较前先确认报告列和 API 设置。I/O workload 通常需要 real time；纯计算还要看 CPU cycles/instructions。

## 20.11 逐层隔离瓶颈

按路径逐层增加：

1. compile-time disabled macro；
2. runtime disabled logger；
3. null sink，无 pattern/I/O 的最低路径；
4. formatter only；
5. memory/ostream sink；
6. `/dev/null` file；
7. page-cache 普通文件；
8. explicit flush/fsync；
9. network/local remote；
10. async queue/多 producer。

相邻差值帮助定位，但非严格可加：CPU cache、分支预测和优化会相互作用。

## 20.12 常见热点与验证工具

### 分配

短消息 memory buffer 可能使用内置容量；大消息、formatter objects、shared_ptr/control block 和 vector 扩容会分配。用 heap profiler或替换 allocator 统计，不要只在源码数 `new`，库内部也会分配。

### 锁争用

多 producer 共享 `_mt` sink 会在 mutex 排队。`perf lock`、profile call stacks、线程等待时间可帮助判断；先比较 1/2/4/8 threads 的 scaling curve。

### 系统调用

```bash
strace -c -f ./build/learn-bench/bench/bench <args>
```

strace 会显著扰动时间，适合统计系统调用类型/数量，不用其 wall time 当真实性能数字。

### CPU profile

```bash
perf stat -r 5 ./your_benchmark
perf record -g ./your_benchmark
perf report
```

看 cycles、instructions、branches、cache misses、context switches 及热点栈。采样报告显示相关性，需要结合源码和对照实验解释。

## 20.13 锁竞争的扩展曲线

理想无共享工作吞吐可能随核心增加，但单 sink 是串行资源：

```text
1 thread:  T
2 threads: 可能 < 2T
8 threads: 可能到平台后下降
```

原因包括 mutex、cache coherence、I/O serialization、scheduler。记录每线程工作量与总工作量：strong scaling 和 weak scaling 是不同实验。

优化方案可能是每线程 sink/文件、sharding、专用 worker 或 batch，但会改变日志顺序、文件数量和运维方式。

## 20.14 false sharing 与对象布局

多个热点 atomic/queue indexes 位于同一 cache line，线程即便改不同字段也会争用。验证步骤：

1. profile 显示 cache coherence/原子热点；
2. 打印/检查成员布局；
3. 做 padding/alignment 的隔离分支；
4. 同 workload 重复比较；
5. 检查对象大小与单线程性能是否退化。

不要未经测量就对所有成员 `alignas(64)`；硬件 cache line 和工作模式不是常数真理。

## 20.15 pattern 成本

不同 flag 成本差异很大：payload copy、level/name、线程 id、日历时间转换、timezone、source location。`formatter-bench` 可单 flag 与组合 pattern 比较。

pattern 在 set 时 compile，避免每条重新 parse；但每条仍执行 formatter sequence。若 pattern 不需要 local time，`need_localtime_` 可跳过转换。

实验要保持同一 log_msg 与输出长度，或明确字节数差异；更长输出本身就需要更多 copy/I/O。

## 20.16 日志级别过滤的成本

三种情况：

- compile-time disabled：宏调用及参数求值可被预处理剔除；
- runtime disabled：读取 atomic level，早期 return，不格式化；
- enabled + null sink：执行格式化和分发，但不真正 I/O。

如果日志参数构造本身昂贵：

```cpp
SPDLOG_DEBUG("state={}", expensive_snapshot());
```

编译期剔除可避免调用；普通函数式 runtime disabled 调用在进入 logger 前可能已经求值参数。根据 API/macro和 active level 验证，不要假设 lazy evaluation。

## 20.17 async queue sizing

队列容量至少涉及：

- burst 到达量；
- consumer service rate；
- 可接受内存；
- block/丢弃预算；
- 单个 `async_msg` 大小与动态 payload；
- shutdown drain time。

Little's Law 的直觉：稳定系统中平均在途数量约等于到达率 × 平均停留时间。但突发、尾延迟和非稳态需要额外余量。容量不是越大越好；大队列隐藏过载并增加最坏端到端延迟。

## 20.18 文件系统 benchmark 陷阱

- page cache 让短测试看起来像内存写；
- 每次复用同一文件会受到大小/碎片/轮转影响；
- 其他进程 I/O 和云盘噪声；
- `fflush` 不等于 `fsync`；
- 清 cache 需要特权且会影响整机，不应在共享环境随意做；
- 磁盘满/配额会改变错误路径。

在临时专用目录运行，报告是否 flush/fsync，重复多轮并保留分布。

## 20.19 统计与可重复性

至少：

- 多轮运行，报告中位数和离散程度；
- 固定输入/seed；
- 先验证输出数量与正确性；
- 隔离明显后台负载；
- 不挑最好的一次；
- 保存原始数据与命令；
- 优化前后同一机器、同一 build flags；
- 变化超过噪声才下结论。

微小于测量噪声的“提升”不应以复杂代码为代价。

## 20.20 性能回归测试

普通 CI 虚拟机噪声大，严格纳秒阈值易 flaky。可采用：

- correctness CI 每次运行；
- benchmark 定期/专用稳定机器运行；
- 对明显数量级退化设宽阈值；
- 保存历史趋势和环境元数据；
- 二进制大小/编译时间也作为指标；
- 发现回归后用 profiler 定位，而非立刻改阈值。

## 20.21 一份 benchmark 报告模板

```text
问题：比较 block 与 overrun_oldest 的业务调用 p99
版本/commit：
硬件/OS/compiler：
构建 flags：Release；LTO?；fmt/std::format?
workload：消息大小、格式、producer、sink
async：queue、worker、policy
计时边界：调用侧 / drain 后端到端
正确性：submitted、processed、discard/overrun
重复方法：warmup、轮数、统计
结果：p50/p99/max、throughput、CPU、memory
profile：热点与系统调用
结论：在这些前提下...
风险：未覆盖...
```

## 20.22 本章实验矩阵

固定 80-byte payload，逐项比较：

1. compile-time disabled vs runtime disabled；
2. null sink `_st` vs `_mt` 单线程；
3. `_mt` 在 1/2/4/8 producer；
4. pattern `%v` vs 带完整时间/source；
5. 短消息 vs 超过内置 buffer 的长消息；
6. sync file vs async block/overrun/discard；
7. queue 64/8192/1M；
8. 1 vs 多 workers；
9. 只调用计时 vs shutdown 后端到端；
10. processed/counters 一致性。

每次只改变一维，最后再做代表性组合。

## 20.23 本章掌握检查

- [ ] 能区分调用延迟、端到端延迟和吞吐。
- [ ] async benchmark 必须同时报告处理/丢弃数量。
- [ ] 能解释 null sink、`/dev/null`、普通文件的不同。
- [ ] 能区分 CPU time 与 real time。
- [ ] 能设计逐层隔离 benchmark。
- [ ] 知道 strace/perf 对程序的扰动和证据边界。
- [ ] 能给 queue size 写出基于 burst/延迟/内存的理由。
- [ ] 不会用单次最好结果宣称优化成功。

下一章：[21 专业工程工作流与 CI](21-engineering-workflow-ci.md)。
