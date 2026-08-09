# 13：用《Unix 网络编程》的视角读 TCP/UDP sinks

本章用经典 Unix socket 编程的知识框架分析 spdlog 的网络输出。内容按当前源码重新讲解，不复刻原书文字。重点不是背 API，而是理解：TCP/UDP 提供什么语义、系统调用可能怎样返回、资源与超时如何管理，以及这些约束怎样影响日志可靠性。

主要源码路线：

```text
include/spdlog/sinks/tcp_sink.h
  → include/spdlog/details/tcp_client.h          Unix 实现
  → include/spdlog/details/tcp_client-windows.h  Windows 实现

include/spdlog/sinks/udp_sink.h
  → include/spdlog/details/udp_client.h
```

## 13.1 socket 是一个内核对象的文件描述符

Unix 下：

```cpp
int fd = ::socket(domain, type, protocol);
```

成功返回非负文件描述符，失败返回 `-1` 并设置 `errno`。fd 只是进程内句柄，真正的 socket 状态、发送缓冲和协议控制块在内核。

`tcp_client` 用 `socket_ == -1` 表示未连接，析构调用 `close()`：

```text
构造/连接成功 ── owns fd ──> 使用 ──> close 或析构
连接/发送失败 ──> 保存错误 ──> close ──> socket_ = -1 ──> 抛异常
```

这是 RAII 包装系统资源。类还应禁止或正确实现复制，否则两个对象可能关闭同一个 fd。当前 client 作为 sink 的值成员使用，阅读时应检查它是否会被复制/移动以及宿主类型的操作是否允许。

## 13.2 地址不是一个简单字符串

网络端点至少包含地址族、IP 地址和端口。TCP client 使用：

```cpp
getaddrinfo(host, service, &hints, &result);
```

它的价值：

- hostname 可解析为一个或多个地址；
- `AF_UNSPEC` 允许得到 IPv4 或 IPv6；
- 返回链表，程序应逐个尝试，不能假设第一个一定可连；
- 释放必须用配对的 `freeaddrinfo()`。

当前 `tcp_client` 正是遍历地址列表并尝试 `socket + connect`。端口先用 `std::to_string` 转为 numeric service，并设置 `AI_NUMERICSERV`。

当前 Unix `udp_client` 则使用 `sockaddr_in + inet_aton`，因此只接受 IPv4 数字地址；虽然配置注释写 host，实际不执行通用 hostname/IPv6 解析。这是读源码胜过只读 API 名称的例子，也可以作为改进练习。

## 13.3 网络字节序

多字节整数在不同 CPU 上可能有不同字节序。网络协议约定 network byte order。UDP client 写端口时调用：

```cpp
sockAddr_.sin_port = htons(port);
```

`htons` 表示 host-to-network short。IP 字符串则由 `inet_aton` 转成网络地址结构。不要用 `memcpy` 把本机结构体直接当跨机器协议；padding、字节序、类型宽度和 ABI 都可能不同。

日志 sink 当前发送的是格式化字符序列，避开了大多数二进制布局问题，但字符编码、换行、消息边界和转义仍需协议约定。

## 13.4 TCP 是字节流，不是消息队列

TCP 提供有序、可靠的**字节流**。一次 `send(100)`，接收方可能经历 `recv(40)`、`recv(60)`；两次 send 也可能被一次 recv 合并。TCP 不保留应用消息边界。

因此接收方必须定义 framing：

- 固定长度；
- 长度前缀；
- 特殊分隔符（例如换行）；
- 自描述编码。

spdlog tcp sink 直接发送 formatter 的字节。如果 pattern 末尾有换行，接收者可以按行切分，但还应考虑 payload 本身是否含换行以及最大消息长度。这是应用协议，而不是 TCP 自动保证。

“TCP 可靠”也不等于“日志服务已经持久化”：send 成功通常只表示本机协议栈接收了数据。要确认远端应用处理/落盘，需要应用层 ACK、重试和去重协议，当前简单 tcp sink 没有这些保证。

## 13.5 短写必须循环

`send` 返回值可能小于请求长度，即使没有致命错误。TCP client 因此维护 `bytes_sent`：

```cpp
while (bytes_sent < n_bytes) {
    auto n = ::send(fd, data + bytes_sent, n_bytes - bytes_sent, flags);
    // 错误/0/成功处理
    bytes_sent += static_cast<size_t>(n);
}
```

这是系统编程的重要习惯：系统调用的成功返回值也要按契约解释，不能只判断是否为负。

进一步审查当前实现：任何 `send < 0` 都关闭连接并抛异常，没有对 `errno == EINTR` 单独重试。对普通日志 sink，这是简化错误策略；若你编写通用 socket helper，通常要明确 EINTR、EAGAIN/EWOULDBLOCK、超时和部分成功分别如何处理。

当 `send` 返回 0 时，当前循环退出。严格协议封装还应决定这是否算未完成写并报告错误，不能让“send exactly”只停在注释里。

## 13.6 非阻塞 connect 与超时

阻塞 `connect` 的等待时间可能很长。当前 TCP helper 在 `timeout_ms > 0` 时：

1. 用 `fcntl(F_GETFL)` 保存原 flags；
2. 加上 `O_NONBLOCK`；
3. 调用 `connect`；
4. 若返回 `EINPROGRESS`，用 `select` 等待 fd 可写；
5. **再用 `getsockopt(SO_ERROR)` 判断 connect 真正结果**；
6. 恢复原 flags；
7. 配置发送/接收超时。

关键点：非阻塞 connect 后“可写”不等于连接成功，也可能表示异步错误已经到达；必须读取 `SO_ERROR`。

`select` 会修改传入的 `timeval`，源码复制 `tv` 再传入，这避免破坏后续配置值。任何 early return 都应恢复 flags；审查这类代码时要逐条错误路径检查，而不是只看 happy path。

## 13.7 TCP_NODELAY 与小包延迟

TCP 可能通过 Nagle 算法合并小写入以提高网络效率。日志常是小消息且关注延迟，当前 client 设置 `TCP_NODELAY`。

这不是免费的“加速开关”：

- 可降低小消息等待；
- 可能增加小包数量、协议开销和拥塞压力；
- 实际效果受发送模式、延迟确认和网络环境影响。

要用端到端延迟与包量测量，而不是看到 `TCP_NODELAY=1` 就断言整体性能更好。

## 13.8 SIGPIPE 为什么危险

向已关闭的 TCP peer 写数据，某些 Unix 系统不仅返回 `EPIPE`，还可能产生 `SIGPIPE`；默认动作可终止整个进程。日志失败不应意外杀死业务进程。

当前实现按平台使用：

- `send(..., MSG_NOSIGNAL)`；或
- socket 选项 `SO_NOSIGPIPE`。

如果两者都不存在，代码在编译期报错，而不是留下运行期隐患。这是一种把平台能力约束提前表达的做法。

注意忽略 signal 并不等于发送成功；程序仍需处理 `send` 的错误返回。

## 13.9 close-on-exec

Unix 程序可能 `fork + exec` 启动子进程。如果日志 socket 被子进程意外继承，会造成：

- 连接迟迟不真正关闭；
- 子进程持有不该访问的通信通道；
- fd 泄漏进长期进程。

源码优先使用 `SOCK_CLOEXEC`，并再设置 `FD_CLOEXEC`。它要求内核在成功 `exec` 时关闭该 fd。这对应系统编程中的资源继承边界与最小权限原则。

创建时原子设置 CLOEXEC 比“创建后再 fcntl”更能避免多线程程序中间窗口；兼容代码仍可能需要 fallback。

## 13.10 UDP 是数据报，不保证到达

UDP 保留每次发送的数据报边界：一个 `sendto` 对应一个 datagram，而不是 TCP 字节流。但 UDP 不保证：

- 到达；
- 只到达一次；
- 按发送顺序到达；
- 不被网络层分片；
- 对端正在监听。

当前 UDP sink 调用一次 `sendto`。成功仅表示内核接受该 datagram，并不证明接收程序收到。`SO_SNDBUF` 调整内核发送缓冲容量，也不会把 UDP 变成可靠协议。

大日志 datagram 更容易触发分片或超过路径/系统限制；任何一个分片丢失都可能使整条消息无法重组。因此用 UDP 传日志时应控制单条大小，并在业务上容忍丢失。

## 13.11 TCP 与 UDP 的选择

| 维度 | TCP sink | UDP sink |
|---|---|---|
| 抽象 | 有连接字节流 | 无连接数据报 |
| 消息边界 | 应用自己 framing | 每次 sendto 保留边界 |
| 可靠/有序 | 传输层保证字节流可靠有序 | 不保证 |
| 过载影响 | 发送阻塞、超时、连接失败 | 可能本地/网络丢弃 |
| 恢复 | 需重连，应用 ACK 才能确认远端处理 | 通常发完即忘 |
| 单条大小 | 流式，无 datagram 上限但要 framing | 应保持较小，受 datagram/MTU 影响 |
| 典型日志取舍 | 更在乎完整性，接受连接成本 | 更在乎低耦合，允许丢失 |

spdlog 的简单 sinks 不是完整日志传输协议。需要 TLS、鉴权、批处理、持久重试、ACK、压缩或磁盘缓冲时，应使用成熟 agent/协议，或把复杂网络工作交给专门组件。

## 13.12 网络 I/O 与 sink 锁

`tcp_sink<Mutex>`/`udp_sink<Mutex>` 继承 `base_sink`。一次 `sink->log` 持锁期间会执行：

```text
formatter → DNS/connect（需要时）→ send/sendto
```

因此同步 `_mt` tcp sink 在网络慢时会让所有共享它的调用线程排队。这保证单个 sink 内消息写入不交叉，但增加尾延迟。

async logger 可以让业务线程先入队，由 worker 执行网络 I/O；如果网络持续慢，有限队列最终仍会满，随后表现由 overflow policy 决定。异步只能移动和缓冲背压，不能消灭背压。

多个 worker 共享同一 `_mt` sink 时，sink mutex 仍串行化网络写。使用 `_st` 只有在能证明该 sink 只被一个 worker/线程访问时才安全。

## 13.13 重连与失败语义

TCP sink 可 lazy connect。发送失败时 client 关闭 fd 并抛错；下一次消息发现未连接，会重新 connect。由此得出：

- 失败的当前消息不会自动可靠重放；
- 下一条可能恢复连接；
- logger 的错误 handler 决定错误如何暴露；
- 连接建立在持有 sink lock 时进行，可能阻塞其他线程；
- 若远端收了一部分后连接断开，没有 message id/ACK 就无法判断是否该重试。

网络系统常遇到“结果未知”：本地看到失败，但远端可能已处理部分数据。要求 exactly-once 时必须在应用层设计唯一 id、确认与幂等，不能只写一个重试循环。

## 13.14 安全边界

当前简单 TCP/UDP sink 本身不提供 TLS、server 身份认证或 payload 加密。不要把口令、token、个人信息直接发送到不可信网络。

还应考虑：

- 日志注入：payload 中换行/控制字符破坏按行协议；
- 资源耗尽：DNS/连接/发送长期阻塞或反复重连；
- 目标配置错误：数据被发到错误主机；
- 敏感字段脱敏应在进入 sink 前完成；
- 错误日志中不要再次泄漏凭证。

安全和可靠性不是由 TCP 选择自动获得的。

## 13.15 本地实验

### TCP 观察实验

若系统有 `socat`，终端 A：

```bash
socat -v TCP-LISTEN:9000,reuseaddr,fork -
```

终端 B 写一个最小程序：

```cpp
#include <memory>
#include <spdlog/logger.h>
#include <spdlog/sinks/tcp_sink.h>

int main() {
    spdlog::sinks::tcp_sink_config config{"127.0.0.1", 9000};
    auto sink = std::make_shared<spdlog::sinks::tcp_sink_mt>(config);
    auto logger = std::make_shared<spdlog::logger>("net", sink);
    logger->set_pattern("%v");
    logger->info("first");
    logger->info("second");
}
```

观察接收端的字节与换行。停止服务端，再次发送，记录错误与下一次重连行为。

不同 `nc` 实现的 listen 参数不一致，所以教程使用 `socat` 表达概念；没有该工具时可自行写一个最小 `socket/bind/listen/accept/recv` server，反而是很好的练习。

### UDP 观察实验

终端 A：

```bash
socat -v UDP-RECV:9001,reuseaddr -
```

将 sender 改为 `udp_sink_mt` 和端口 9001。先不启动接收端发送，观察 sender 可能仍报告成功，借此理解 UDP 成功语义。

### 系统观察工具

```bash
strace -f -e trace=socket,connect,sendto,send,close,fcntl,select \
  ./your_network_example
ss -tnp
ss -unp
```

容器或受限开发环境可能禁止 ptrace，使 `strace` 报权限错误；这属于观察工具受限，不等于 socket 程序失败。

`tcpdump` 通常需要额外权限，且可能捕获敏感流量；只在授权的本地/测试网络使用，并限制接口、主机和端口范围。

## 13.16 源码审查练习

1. 给 TCP send 画出短写、EINTR、0、EPIPE、timeout 五条分支，标注当前实现行为。
2. 解释为什么 `select` 返回可写后还必须检查 `SO_ERROR`。
3. 将 Unix UDP client 的地址解析改成 `getaddrinfo` 思路，列出 IPv4/IPv6、资源释放和多地址尝试测试，不必马上提交实现。
4. 设计长度前缀 framing：选择字节序、最大长度、畸形输入处理。
5. 写出“至少一次”日志传输需要增加哪些状态：序列号、持久队列、ACK、重试、去重。
6. 讨论持有 sink mutex 进行 DNS/connect 的优缺点，以及把连接移到专用 worker 后新增的状态同步问题。

下一章：[14 用 C++ 并发经典教材的视角读异步日志](14-cpp-concurrency.md)。
