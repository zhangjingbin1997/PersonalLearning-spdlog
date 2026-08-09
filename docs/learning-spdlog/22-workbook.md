# 22：分级实验手册与参考思路

这一章用于检验是否真正掌握。先只看“任务”和“验收”，独立尝试；卡住 30～45 分钟后再看提示；完成后再对照参考思路。参考思路解释判断依据，不提供可直接照抄的完整项目答案。

本章侧重工程技能与渐进实现。完成 Level A、B 后，配合 [30 本质层实验册](30-deep-workbook.md) 训练形式化不变量、并发反例、I/O 故障模型和源码答辩。

建议目录：

```text
tutorial_work/
├── lab01-build/
├── lab02-raii/
├── ...
└── notes/
```

每个实验提交四样东西：代码、测试/命令、结果记录、100～300 字复盘。

## 使用规则

1. 开始前写预测，不允许先运行再“预测”。
2. 失败时保留第一条错误和完整命令。
3. 参考答案只在自己的证据之后阅读。
4. 任何并发实验必须有超时，避免 CI 永久卡住。
5. 文件/网络实验只使用临时目录和本地端口。
6. 性能实验先验证正确处理数量。

# Level A：语言与构建地基

## Lab 1：四阶段错误分类

### 任务

为最小 spdlog consumer 依次制造：

1. include 文件名写错；
2. `logger->info` 参数类型不合法；
3. 使用 compiled header 但不链接库；
4. 程序中访问空 shared_ptr。

### 验收

表格记录每个错误发生于配置/预处理/编译/链接/运行哪个阶段，第一条关键信息和修复。

### 提示

用 `cmake --build ... --verbose -j 1` 区分 compile command 与 link command；运行错误用 GDB/ASan。

### 参考思路

1 通常在预处理；2 在模板实例化/编译；3 是 undefined reference 链接错误；4 是运行期生命周期/空指针问题。CMake 配置成功不能证明之后四层成功。

## Lab 2：RAII 文件所有者

### 任务

实现最小 `file_owner`：构造打开文件、析构关闭、不可复制、可移动，提供 `write(std::string_view)` 与 `flush()`。本实验 target 使用 C++17；若坚持 C++11，可改为 `write(const char *, size_t)`。

### 验收

- 打开失败不泄漏；
- move 后目标可写，源可析构；
- repeated close 安全或被 API 禁止；
- 写失败策略明确；
- ASan/测试通过。

### 提示

成员用 `FILE* fp_{nullptr}`；move constructor 应取得指针并把源置 null。考虑使用 `unique_ptr<FILE, deleter>` 是否能减少手写特殊成员。

### 参考思路

若专用类还需 filename、reopen、错误上下文，手写包装合理；若只需要 close，unique_ptr custom deleter 可获得 Rule of Zero/简化。移动源必须解除所有权，防 double fclose。

## Lab 3：声明翻译器

### 任务

给以下 10 个源码声明逐词写中文：logger 两个 `sinks()` overload、formatter `clone()`、factory `create`、async logger class 声明、log_msg_buffer move assignment 等。

### 验收

每个声明回答：调用者/对象 const、参数借用、返回所有权、virtual、模板推导、异常承诺。

### 提示

先找函数名，再向左右读，不要整行背。

### 参考思路

如果解释里只有“这是一个函数”，说明粒度不够。尤其要能说出 `unique_ptr` 返回代表新所有权、`const &` 代表本次只读借用、`override` 提供编译器检查。

## Lab 4：compiled 与 header-only 二进制比较

### 任务

同一个最小 main 分别链接两个 target，干净构建并记录：编译命令、链接命令、构建时间、executable size、`nm -C` 结果。

### 验收

解释实现代码在哪个翻译单元实例化/生成，不能只说“一个有库一个没库”。

### 提示

使用两个独立 build trees，避免 cache；Release/Debug 必须一致。

### 参考思路

header-only target 没有独立 archive，但 consumer 编译头文件实现；compiled target 链接 libspdlog。最终 executable 大小未必简单谁更大，链接器 dead stripping/inline 会影响。

# Level B：架构、生命周期与算法

## Lab 5：用 GDB 验证同步调用链

### 任务

用一个 logger + file sink，断点记录：

```text
logger::log_
logger::log_it_
logger::sink_it_
base_sink::log
basic_file_sink::sink_it_
file_helper::write
```

### 验收

画调用栈，并标出两次格式化、两层 level filtering、mutex、buffer/view 有效区间。

### 提示

inline/template 断点可用 `rbreak`；若被优化掉确认 Debug。

### 参考思路

参数 fmt 在 logger 层形成 payload；pattern 在具体 sink 形成最终行。logger 和 sink 各有 level；base sink 公共 log 持锁，派生 sink_it 不重锁。

## Lab 6：collecting sink

### 任务

完成第 10 章 collecting sink，并增加：最大保留条数 N、超出后覆盖最老、snapshot、clear。

### 验收

- 单/多线程计数正确；
- snapshot 不借用内部存储；
- 容量 0、1、N 边界；
- pattern 生效；
- TSan 无报告。

### 提示

可复用 circular queue 或 deque；getter 要锁，但不要在已经由 base 持锁的 sink_it 再锁同一 mutex。

### 参考思路

返回 vector<string> 副本最容易定义安全语义。返回 const reference 会让锁在函数返回时释放，另一个线程修改时引用不再安全。若为性能改 visitor，必须写清 callback 在锁内不能重入。

## Lab 7：环形队列模型测试

### 任务

用 `std::deque<size_t>` 做 reference model，运行固定 seed 随机 push/pop 10,000 次，对比 `circular_q`。

### 验收

- 覆盖容量 0、1、2、17；
- 验证 size/empty/full/front/at/overrun；
- failure 打印 seed 和操作序列；
- 测 copy、move construction/assignment。

### 提示

model 满时 push 前 pop_front，并增加 model overrun。不要在空队列调用 front。

### 参考思路

property 比手写几个例子覆盖更多回绕组合；固定 seed 保证复现。发现失败后缩短操作前缀，转成永久 regression case。

## Lab 8：pattern parser 黑盒测试

### 任务

不先看实现，按语法设计测试：普通文本、`%%`、known/unknown flags、padding、truncate、末尾 `%`、empty pattern、custom flag。

### 验收

画状态机/等价类表，然后对照 `compile_pattern_` 找遗漏。

### 提示

测试 formatter 输出，不断言内部 vector 类型；固定时间/时区相关输入，避免脆弱当前时间断言。

### 参考思路

黑盒先行避免测试只复制实现。对照后补边界，尤其 parser 遇到不完整 token 时的契约。测试外部行为比检查 formatter objects 数量稳定。

## Lab 9：所有权故障注入

### 任务

分别构造并修复：

- sink 保存 payload view；
- async logger 的 pool 提前销毁；
- shared_ptr 环；
- vector 扩容后使用旧元素引用。

### 验收

每个问题有所有权图、最小复现、ASan/错误证据或语言规则说明、修复后测试。

### 提示

不是所有 UB 每次都被 ASan 捕获；工具没报不等于正确。shared 环可用析构计数观察。

### 参考思路

跨调用保存 payload 应深拷贝；pool 要由 registry/外部 shared owner 保活；反向观察用 weak_ptr 破环；不要跨 vector reallocation 保存元素地址，或 reserve/使用稳定句柄并写明约束。

# Level C：系统、网络和并发

## Lab 10：有界 blocking queue

### 任务

实现支持 `push/pop/close` 的 queue。满时 producer 等待，空时 consumer 等待，close 后禁止新 push，已有元素可 drain。

### 验收

- 0/1/多 producer-consumer；
- close 空队列唤醒 consumer；
- close 满队列唤醒 producer 并返回失败；
- 所有线程 join；
- 无固定 sleep 依赖；
- TSan 通过。

### 提示

状态是 `{deque, capacity, closed}`，全部由同一 mutex 保护。两个 predicate：`closed || !full`、`closed || !empty`。状态变化后 notify 相应等待者。

### 参考思路

pop 在 `closed && empty` 才返回 false；close 后仍可取完队列。close 必须 notify_all，因为多个等待者都需重新判断并退出。不要让析构隐式 close 但线程仍访问已销毁 this。

## Lab 11：atomic 发布实验

### 任务

写 producer 设置普通 data 再设置 atomic ready，consumer 等 ready 后读 data。分别研究 relaxed 与 release/acquire，并用 happens-before 图解释。

### 验收

结论不得依赖“我运行一百万次没错”；必须引用语言关系。另解释 spdlog level relaxed 为什么无需发布其他数据。

### 提示

TSan 可能对 relaxed + ordinary data 报 race，也可能实验表面值一直正确。release/acquire 只在 load 读到对应 release sequence 时建立同步。

### 参考思路

producer 的 data write sequenced-before release store；consumer acquire load 读到 true，release synchronizes-with acquire，于是 data write happens-before read。level 是独立 atomic 状态，无 accompanying payload 发布。

## Lab 12：TCP framing receiver

### 任务

写本地 TCP server，故意每次 `recv` 只给小 buffer。先用换行 framing，再设计 4-byte network-order length prefix。

### 验收

- 能处理一条跨多个 recv；
- 能处理一次 recv 含多条；
- 最大长度限制；
- peer 中途断开；
- malformed length；
- 不把 recv buffer 当自动 null-terminated 字符串。

### 提示

维护 persistent receive buffer；循环解析完整 frame，剩余字节保留到下次。长度先 `ntohl`，在分配前检查上限。

### 参考思路

TCP 只提供 bytes，parser 自己决定 frame 完整性。recv 返回 0 表示 orderly shutdown；负值区分 EINTR/其他错误。不要为恶意长度直接分配数 GB。

## Lab 13：系统调用与缓冲

### 任务

写 10,000 条 file logs，比较：每条 flush、末尾 flush、调用 internal sync（仅实验）三种模式的 syscall 数量与时间。

### 验收

报告 fwrite/fflush/fsync 语义、strace counts、wall time、故障模型；不宣称 fsync 绝对防所有硬件故障。

### 提示

strace 用于计数会扰动性能；时间用不带 strace 的重复运行。使用临时目录。

### 参考思路

末尾 flush 通常减少 write；每条 fsync 代价大得多。普通 flush 主要推进 stdio→kernel，fsync 再请求 kernel→持久层。文件系统/硬件仍影响保证。

# Level D：性能、交付与真实变更

## Lab 14：异步过载矩阵

### 任务

用慢 test sink，组合 queue 64/8192、producer 1/4/8、block/overrun/discard，测调用 p50/p99、端到端、processed 和 counters。

### 验收

每个结果 `submitted = processed + 可解释的丢弃/在途`；结束前 drain；报告 workload/build/机器。

### 提示

overrun_oldest 的 overrun counter 与最终处理量关系要考虑 worker 同时消费；不要预设精确丢失数，只做守恒和边界分析。

### 参考思路

block 会把下游压力传回 producer，调用尾延迟升高但不丢；非阻塞策略保持调用侧但牺牲消息。大队列缓冲 burst，也提高积压时端到端延迟和内存。

## Lab 15：安装树验尸

### 任务

安装 static/shared/header-only 到三个空 prefix，用独立 consumer 逐个 `find_package`，检查 target properties、runtime dependencies 和包内容。

### 验收

- consumer 不引用源码树；
- 移走源码仍可构建（安装内容完整）；
- shared runtime 可找到 library；
- Debug/Release 配置明确；
- `.cmake/.pc/version` 存在；
- CPack 解包后再消费成功。

### 提示

用 CMake `--debug-find-pkg=spdlog`，verbose build，`readelf/ldd`。不要安装到系统目录。

### 参考思路

install 成功只证明复制规则执行；独立 consumer 才证明 usage requirements、依赖和 config 正确。shared 还要过 runtime loader 这一关。

## Lab 16：一次真实回归修复

### 任务

从 tests 或 issue history 选一个小边界，完成问题陈述、红测试、最小修复、工具矩阵、diff review 和提交说明。

### 验收

- 修改前测试确实失败；
- diff 不含无关重排；
- 正常、边界、失败路径有证据；
- 必要平台/配置考虑；
- 提交正文解释机制；
- 性能热路径变更有数据。

### 提示

可从 `circular_q` moved-from、rotating cached size、custom formatter clone、registry cleanup 中选教学题，但先确认当前版本是否已经修复，避免编造 bug。

### 参考思路

成熟仓库最有价值的能力是限制变更面。若问题已被现有测试覆盖，可改做测试可读性/失败信息分析，不要为了练习强行改变正确实现。

# 综合口试题

每题要求“结论 + 源码符号 + 实验证据”：

1. 为什么 header-only 仍然需要链接 Threads target？
2. logger 与 sink 两层过滤分别解决什么？
3. 同步 log_msg 借用 payload 为什么安全，async 为什么不安全？
4. base sink 的锁保护什么，为什么不只锁 fwrite？
5. condition variable 的 notify 为什么不能代替 predicate？
6. atomic relaxed 在 level 上为何足够？
7. TCP send 成功、fflush 成功、fsync 成功分别证明到哪一步？
8. registry raw default pointer 换来了什么性能和并发限制？
9. pattern compile 怎样把低频工作移出热路径？
10. static/shared/header-only 各把代码生成责任放在哪里？
11. async throughput 高为何可能只是丢得快？
12. 怎样证明一个安装包真的可供他人使用？

# 评分标准

每个实验 0～4 分：

| 分数 | 标准 |
|---:|---|
| 0 | 未运行或无法复现 |
| 1 | happy path 能跑，但不能解释 |
| 2 | 有测试和基本原理，缺边界/失败路径 |
| 3 | 正常、边界、失败均有证据，能指出取舍 |
| 4 | 还有工具验证、跨配置分析、清晰复盘，可教给别人 |

不要追求一次全 4。先完成 Level A/B 到 3 分，再进入并发与网络；扎实来自重复构建模型和证据链。

# 每周复盘模板

```text
本周我能脱稿解释：
本周最重要的源码证据：
我预测错的地方：
工具告诉我、但源码肉眼不明显的地方：
一个仍未解决的问题：
下周要重复的旧知识：
实验 commit：
```

回到总路线：[教程目录](README.md)；经典教材计划：[15 章](15-classic-books-roadmap.md)。
