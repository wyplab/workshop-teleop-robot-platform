# 04 · TCP 字节流与 Reactor

[上一章 · 登录、服务选择与设备身份](03-登录、服务选择与设备身份.md) · [课程目录](../项目学习指南.md) · [下一章 · 信令拆包与重连](05-信令拆包与重连.md)

> 现场提问：服务端和客户端各有一份"长得差不多"的网络库，为什么不用一套？`recv` 为什么不能保证一次拿到完整的一帧信令？历史上的服务进程为什么曾经把一个 CPU 核跑满？新连接偶发的 `std::bad_weak_ptr` 和网络库有什么关系？

本章回到第三章结尾提出的问题：操作系统何时通知可读、字节进入哪个缓冲区、读写游标如何推进。按"一条连接从被接受到被关闭"的顺序阅读。第一遍只看事件循环骨架，第二遍追读写游标和发送队列，第三遍用真实运行的 mini-Reactor 实验复核。信令业务语义（JOIN 之后发生什么）留到[第五章](../项目学习指南.md#学习路线)，本章只回答"传输层做了什么"。

## 1. 为什么需要自己的网络库

### 1.1 两份拷贝的分工

项目里有两套结构几乎相同的网络库，不是复制粘贴事故，而是平台约束：

|对照项|ENET/EdoyunNet（服务端）|ECloudAssistant/Net（客户端）|
|---|---|---|
|运行平台|Linux（WSL Ubuntu 演示）|Windows（Qt 桌面程序）|
|就绪通知|`epoll` + `eventfd` 唤醒，见 [EpollTaskScheduler.cpp](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L12)|`select`，无唤醒通道，靠 50ms 超时兜底，见 [SelectTaskScheduler.cpp](../../ECloudAssistant/Net/SelectTaskScheduler.cpp#L59)|
|使用者|SigSvr、RtmpSvr、LoginSvr、LoadBanceSvr、RobotSim 的连接端|SigConnection、RTMP 推拉、RemoteManager 的 [EventLoop(2)](../../ECloudAssistant/UI/center/RemoteManager.cpp#L21)|
|连接注册时机|[StartReading 延迟注册](../../ENET/EdoyunNet/TcpConnection.cpp#L23)|[构造函数内注册](../../ECloudAssistant/Net/TcpConnection.cpp#L22)，差异见第 5 节问题 D|

两份库的类名和协作关系一致：`EventLoop` 持有若干 `TaskScheduler`，每个调度器独占一个线程、一组定时器和一张通道表；`TcpServer`/`TcpSocket` 负责监听与建连；`TcpConnection` 聚合读写缓冲和 `Channel`；业务层只通过三个回调（读、关、断开）接入。

~~~mermaid
graph TB
    subgraph 事件循环层
        EL[EventLoop num_threads] --> TS0[TaskScheduler #0 + 线程]
        EL --> TS1[TaskScheduler #1 + 线程]
    end
    subgraph 调度器内部
        TS0 --> TQ[TimerQueue 定时器表]
        TS0 --> CH[Channel 表 fd→事件]
        TS0 --> PT[pending_tasks_ 任务队列]
    end
    subgraph 连接层
        ACC[Acceptor 监听 fd] --> CH
        TC[TcpConnection] --> CH
        TC --> BR[BufferReader 读游标]
        TC --> BW[BufferWriter 发送队列]
    end
    BIZ[业务回调 SigConnection 等] --> TC
    BIZ -.->|AddTimer| TS0
    OTHER[其他线程] -.->|Post| TS0
~~~

### 1.2 没有它会怎样

先用现实案例理解。想象一个只有一部电话的接待台（阻塞 I/O）：接线员接起一个电话后必须等对方说完、查完、答复完才能接下一个。后来的呼入只能在队列里响铃。把每个呼入配一个接线员（每连接一线程）看似解决，但本项目两类服务让这个方案很快失真：

- 同一服务里有等待操作的管理连接，也有约 50 Hz 的控制指令和 10 Hz 的遥测。只按 5 秒心跳估算会低估活跃连接的工作量。为每条空闲连接常驻一个阻塞线程又要支付线程栈和切换开销。
- 若在发布线程逐个阻塞发送，慢观众会拖住后面的观众。独立发送线程也能隔离等待，但要为每个线程付出栈和调度成本。这里选择非阻塞发送、登记积压，再由可写事件继续。

Reactor 把已接管的连接交给多路复用器监听，少数线程集中等待就绪，再分派给回调执行非阻塞读写。就绪只表示可以尝试操作，实际进度看系统调用返回值。即使用阻塞线程读 TCP，也要处理半包和粘包。

规模补充说明：Windows `select` 的 `fd_set` 默认容量只有 64（`FD_SETSIZE`），Linux 是 1024。当前演示规模（个位数机器人 + 少量观看窗）远在限内；这也是客户端保留 `select` 而服务端用 `epoll` 的现实理由之一。若未来单机要挂几百路连接，客户端这份需要换 `WSAPoll`/IOCP，服务端这份已满足。

### 1.3 与第 3 章的衔接

第三章的登录页用 `QTcpSocket` 走了两跳；从信令连接开始（[RemoteManager::Init](../../ECloudAssistant/UI/center/RemoteManager.cpp#L24)）换成了自研 `TcpSocket` + `SigConnection`。同一个进程里两种网络入口并存：Qt 套接字跑在 Qt 事件循环上，自研库跑在自己的 IO 线程上，断点不能互串。

## 2. 技术原理

### 2.1 TCP 是字节流，不是消息流

现实案例：水管和快递。快递（UDP 或"消息式"协议）一件是一件；水管（TCP）拧开阀门流出来的是连续的水，你拿杯子接多少完全取决于你接的时机和杯子大小——对方一次倒了 3 杯，你可能分 5 次接到，也可能两次就全接到。这就是**半包**（一帧分几次到）和**粘包**（多帧一次到）的本质：它们不是 TCP 的错误，而是应用层没有"帧"概念时的必然现象。TCP 保证的只有字节顺序和可靠性，从不保证"一次 recv 对应一次 send"。

让字节流重新变成消息，常用三种帧设计：

|方案|原理|优点|缺点|本项目使用|
|---|---|---|---|---|
|固定长度|每帧长度写死|实现最简单|长消息浪费、短消息装不下，长度一变两端都要改|设备列表文本（[256 字节定长](03-登录、服务选择与设备身份.md#54-固定-256-字节为什么可能少设备)）|
|分隔符|用 `\r\n` 等标记边界|文本友好|内容里出现分隔符要转义；必须逐字节扫描|RTMP/HTTP 部分场景（后续章节）|
|长度前缀|帧头声明整帧长度，先读头再按长度收|一次定位、支持任意二进制；读完即可整帧消费|头本身也可能半包，需要"至少有头才读长度"的两段式|信令 `packet_head{len, cmd}`，见 [defin.h#L58](../../ECloudAssistant/UI/tool/defin.h#L58)|

信令包头是两个 `uint16_t`，`#pragma pack(push,1)`（[defin.h#L8](../../ECloudAssistant/UI/tool/defin.h#L8)）保证无填充。`len` 是**整包长度含头**，`cmd` 是命令字（枚举显式指定 `uint16_t`，JOIN = 5，HEARTBEAT = 14，见 [defin.h#L22](../../ECloudAssistant/UI/tool/defin.h#L22)）。

### 2.2 就绪通知：select 与 epoll 的取舍

**select** 的模型是"每次调用都把关心的 fd 集合抄给内核，内核线性扫一遍，返回哪些就绪了"：

~~~c
select(maxfd+1, &read_set, &write_set, &except_set, &timeout);
// 返回后用 FD_ISSET 逐个检查
~~~

这里运行的是 [Winsock select](https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-select)。`fd_set` 用计数和 SOCKET 数组表示，受 `FD_SETSIZE` 限制。Windows 忽略首参 `nfds`，POSIX 才用它限定扫描范围。返回时集合只保留就绪项，所以[集合变化时重建备份](../../ECloudAssistant/Net/SelectTaskScheduler.cpp#L68)，每轮复制工作集，返回后仍要[遍历通道检查 FD_ISSET](../../ECloudAssistant/Net/SelectTaskScheduler.cpp#L149)。备份节省重建工作，无法省掉分派扫描。

**epoll** 通过 `epoll_ctl` 增删改内核关注项，应用逐项处理就绪列表。[这次等待](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L102)最多返回 512 项。假设 1000 条连接中 3 条就绪，应用只需遍历返回的 3 项。若有 600 条就绪，则一次取不完。这里的收益来自减少稀疏就绪时的扫描，不能推出注册恒为 O(1)。

**水平触发与边缘触发**　像门铃和门口的指示灯。ET 关注变化，通常要在非阻塞模式下读到 EAGAIN。LT 在条件持续满足时还会报告。[Linux 事件掩码](../../ENET/EdoyunNet/Channel.h#L9)没有 EPOLLET，Windows select 也按当前就绪状态工作。内核还有 8 字节没读，下一轮可能再次报告。若 8 字节已进应用缓冲，内核不负责提醒你继续解析。漏装回调、连接关闭或缓冲丢弃都不能靠 LT 保障。

### 2.3 事件循环该睡多久：超时计算

Reactor 主循环每轮做三件事：处理到期定时器 → 等待 IO 事件 → 执行投递的任务。"等待"不能是死等也不能是空转，超时按下式取：

~~~text
timeout = 有定时器 ? max(0, 最近到期时刻 − now) : −1（无限等）
~~~

其中"最近到期时刻"来自定时器表 `events_`（按 `<到期时间戳, id>` 排序的 `std::map`，首元素即最近，见 [Timer.h#L70](../../ENET/EdoyunNet/Timer.h#L70)）。**为什么 id 要进 key**：两个定时器可能在同一毫秒到期，`pair` 相同时 `std::map` 视为同一个键，第二次 `emplace` 会插入失败；把唯一的 `TimerId` 拼进 key 保证共存，同毫秒内按 id 序弹出。

**理论算例**。心跳定时器间隔 5000ms，在 steady 时钟 T=100000ms 处注册，下一次到期 T=105000。事件循环在 T=103200 醒来：

1. `HandleTimerEvent`：队首 105000 > 103200，无到期，什么都不做。
2. `TimeUntilNextExpiration`：105000 − 103200 = 1800，返回 1800。
3. `epoll_wait(..., 1800)`：若无 IO 事件，睡 1.8 秒；期间收到 JOIN 则立即返回。
4. [服务端重排](../../ENET/EdoyunNet/Timer.cpp#L74)以回调结束后的当前时间为基准。105000 ms 开始，执行 300 ms，周期 5000 ms，新期限为 105300 + 5000 = 110300 ms。若按原期限递推则是 110000 ms。前者不会连续追赶错过的周期，代价是可能累积漂移。

Windows 的 [GetPollTimeout](../../ECloudAssistant/Net/TaskScheduler.cpp#L56) 给单次 select 请求的等待时间设 50 ms 上限。任务等待还包括系统调度、正在执行的回调和排队时间。比如还要等 35 ms，随后前序回调耗时 40 ms，合计已达 75 ms。`Stop` 也要等循环重新检查状态。Linux 可[写 eventfd](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L44)打断等待，仍不能抢占运行中的回调。

### 2.4 读游标：BufferReader 的三个区间

`BufferReader` 用一对下标把一个 `std::vector<char>` 划成三段（[BufferReader.h](../../ENET/EdoyunNet/BufferReader.h)）：

~~~text
| 0 .. reader_index_ | reader_index_ .. writer_index_ | writer_index_ .. size |
      已读（可回收）            可读（Peek 窗口）              可写（recv 落点）
~~~

- `ReadableBytes() = writer_index_ − reader_index_`：协议层能安全解析的字节数。
- `Retrieve(len)`：消费 len 字节，只动 `reader_index_`；当 `reader_index_ ≥ buffer_.size()/2` 时把剩余数据 `memmove` 回头部（[BufferReader.cpp#L45-L52](../../ENET/EdoyunNet/BufferReader.cpp#L45)）。**为什么有这个阈值**：`vector` 只增不减，若每次消费都搬移，大量小包时每包一次 memmove；若从不搬移，缓冲只涨不缩。折中是"读指针越过一半才搬一次"，摊还后每个字节最多被搬一次。
- `MakeSpace()`（读之前调用）：保证至少 4096 字节可写。两份库策略顺序不同——服务端先[扩容](../../ENET/EdoyunNet/BufferReader.cpp#L55)（到 16MB 上限）再搬移；客户端先[搬移回收](../../ECloudAssistant/Net/BufferReader.cpp#L40)再扩容。客户端顺序更省内存，服务端顺序更少搬移次数；差异不影响正确性。
- `Read(fd)` 返回四态（[BufferReader.cpp#L78](../../ENET/EdoyunNet/BufferReader.cpp#L78)）：`>0` 读到的字节数；`0` 对端关闭（EOF）；`−1` 暂无数据（EAGAIN/EINTR，不是错误）；`−2` 真错误或**缓冲满且搬移无效**——后者含义是"对端在灌数据而协议没把包拆走"，是应用层背压失守的信号。

**游标演算**（假设两次读取分别得到 4096、1904 字节，T8 并不强制分段）。初始 `size=2048`，对端写入 6000 字节：

|步|动作|reader|writer|size|说明|
|---|---|---:|---:|---:|---|
|1|Read：MakeSpace，可写 2048 < 4096，reader=0 无可回收 → resize|0|0|6144|扩 4096|
|2|space = min(4096, 6144) = 4096，recv 拿到 4096|0|4096|6144|返回 4096|
|3|Read：可写 2048 < 4096，reader=0 → resize|0|4096|10240|再扩 4096|
|4|space = min(4096, 6144) = 4096，recv 拿到剩余 1904|0|6000|10240|返回 1904|
|5|Retrieve(5120)：reader 越过 size/2 → memmove 紧凑|0|880|10240|容量不变，内容前移|
|6|Read：无新数据 → −1；对端关闭后 → 0|—|—|—|四态中的最后两态|

### 2.5 写队列：BufferWriter 的记账

发送比接收简单：`Append` 把整包挂进 `std::queue<Packet>`，`Send(sockfd)` 每次从队首发。关键机制是**短写续发**：`send` 可能只发出去半个包（内核发送缓冲满），此时不 pop，而是把 `writeIndex` 前进实际发出的字节数（[BufferWriter.cpp#L66-L79](../../ENET/EdoyunNet/BufferWriter.cpp#L66)），下次从 `pkt.data.get() + pkt.writeIndex` 续发。`send` 用 `MSG_NOSIGNAL`（服务端，防 SIGPIPE）；客户端 Windows 无 SIGPIPE，flag 为 0。

`count` 变量控制一次 `Send` 最多"连发到底"多少包：每完整发完一个包 `count+1` 并 pop，循环继续；遇到 EAGAIN 置 `ret=0` 退出，剩余的交给 `EPOLLOUT` 事件再驱动。服务端连接把队列上限设为 500 包（[TcpConnection.cpp#L13](../../ENET/EdoyunNet/TcpConnection.cpp#L13)），`SendStream` 另加 8 MiB / 2 秒两道闸门（见第 5 节问题 E）。

## 3. 源码分析：一条连接的一生

按程序实际执行顺序讲。以下行号对应本次工作区快照，代码变动后按函数名搜索。

### 3.1 启动：从 main 到三步主循环

服务端以 SigSvr 为例（[SigServer main.cpp#L38-L45](../../ENET/SigServer/main.cpp#L38)）：

~~~cpp
EventLoop loop(1);
auto sig_server = SigServer::Create(&loop);
sig_server->Start(bindIp, port);
~~~

[EventLoop::Loop](../../ENET/EdoyunNet/EventLoop.cpp#L68) 为每个线程创建一个 `EpollTaskScheduler`：构造函数里 `epoll_create1` 建事件表、`eventfd` 建唤醒通道并把后者注册进 epoll（[EpollTaskScheduler.cpp#L12-L22](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L12)），随后 `std::thread(&TaskScheduler::Start)` 启动。注意 `Loop()` 在 `EventLoop` **构造函数里被调用**（[EventLoop.cpp#L7](../../ENET/EdoyunNet/EventLoop.cpp#L7)）——对象构造完线程已在跑，这就是第二章"构造即启动"生命周期的又一实例。

调度器主循环只有三步（[TaskScheduler.cpp#L14-L25](../../ENET/EdoyunNet/TaskScheduler.cpp#L14)）：

~~~cpp
while(!is_shutdown_)
{
    this->timer_queue_.HandleTimerEvent();  // 1. 到期定时器
    this->HandleEvent();                    // 2. IO 事件（内部按定时器算等待）
}
~~~

客户端版本多一步 `RunPendingTasks()` 显式调用（[TaskScheduler.cpp#L23-L35](../../ECloudAssistant/Net/TaskScheduler.cpp#L23)）；服务端把它放进 `HandleEvent` 尾部（[EpollTaskScheduler.cpp#L141](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L141)），效果一致。

### 3.2 监听：Acceptor::Listen 的七步

[TcpServer::Start](../../ENET/EdoyunNet/TcpServer.cpp#L29) → [Acceptor::Listen](../../ENET/EdoyunNet/Acceptor.cpp#L19)：关旧 fd → `socket()` → 建 `Channel` → `SetNonBlock + SO_REUSEADDR + SO_REUSEPORT` → `bind` → `listen(1024)` → 给 Channel 挂 `OnAccept` 回调并 `EnableReading` 后交给 `loop_->UpdateChannel`。**监听 fd 永远注册在 0 号调度器**（[EventLoop.cpp#L51-L58](../../ENET/EdoyunNet/EventLoop.cpp#L51) 注释），accept 单线程完成，规避了 Linux 多进程/多线程同时 accept 的"惊群"问题——本项目没有用 `SO_REUSEPORT` 横向扩展 accept，`SetReusePort` 只是为了演示脚本快速重启时端口能立即复用。

### 3.3 接受连接：从 epoll_wait 回调到 StartReading

一条新连接到达后（设 0 号调度器线程在 `epoll_wait` 阻塞）：

~~~mermaid
sequenceDiagram
    participant K as 内核
    participant E as EpollTaskScheduler::HandleEvent
    participant A as Acceptor::OnAccept
    participant S as TcpServer（回调）
    participant C as TcpConnection
    K->>E: listen fd 可读（LT）
    E->>A: Channel::HandleEvent → read_callback_
    loop 直到 EAGAIN
        A->>K: accept4(SOCK_NONBLOCK|SOCK_CLOEXEC)
        K-->>A: 新 fd（示例 11）
        A->>S: new_connectCb_(11)
        S->>S: OnConnect(fd)：make_shared TcpConnection
        S->>S: AddConnection(fd, conn)、SetDisConnectCallback
        S->>C: StartReading()：装四个回调 + EnableReading
        C->>E: task_schduler_->UpdateChannel(channel_) → EPOLL_CTL_ADD fd11
    end
    E->>E: RunPendingTasks()
~~~

三个值得停留的细节：

1. **循环 accept 到底**（[Acceptor.cpp#L76-L101](../../ENET/EdoyunNet/Acceptor.cpp#L76)）：一次事件可能积压多个已完成连接，`accept4` 返回 `EAGAIN` 才收手；`EINTR` 是被信号打断，`continue` 重试。没有回调时直接 `close(fd)`，不让半成品连接悬挂。
2. **注册时机的两份差异**。服务端把"装回调 + 注册进 epoll"从构造函数挪到了 [StartReading](../../ENET/EdoyunNet/TcpConnection.cpp#L23)，由 `TcpServer` 在**共享所有权和业务回调都就位之后**调用（[TcpServer.cpp#L11-L21](../../ENET/EdoyunNet/TcpServer.cpp#L11)）；客户端副本仍在[构造函数里注册](../../ECloudAssistant/Net/TcpConnection.cpp#L22)。这是历史缺陷（第 5 节问题 D）只在一侧修复的结果。
3. **回调持有弱引用**。四个 Channel 回调用 `weak_ptr` 捕获连接（[TcpConnection.cpp#L27-L39](../../ENET/EdoyunNet/TcpConnection.cpp#L27)），触发时 `weak.lock()` 拿到本次回调的强引用。这样回调执行期间连接不会被析构（锁住了 shared_ptr），而回调结束后也不阻止析构（weak 不计数）。

### 3.4 读事件：四态返回值到业务拆帧

fd 11 可读后（[EpollTaskScheduler.cpp#L112-L138](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L112) 先在锁内取 `ChannelPtr` 副本再回调，防止回调关闭连接把 Channel 析构）：

~~~mermaid
flowchart TD
    A[Channel::HandleEvent EVENT_IN] --> B[TcpConnection::HandleRead]
    B --> C{read_buffer_->Read fd}
    C -->|>0 n| D[writer_index_ += n]
    D --> E{readCb_ 存在?}
    E -->|是| F[readCb_ = 业务 OnRead 拆帧]
    F -->|返回 false| G[Close]
    F -->|true| H[结束本轮]
    E -->|否| H
    C -->|-1| H
    C -->|0 或 -2| G
~~~

业务侧的拆帧循环是本章的枢纽。客户端信令连接的实现（[SigConnection.cpp#L89](../../ECloudAssistant/Net/SigConnection.cpp#L89)）：

~~~cpp
while (buffer.ReadableBytes() >= sizeof(packet_head))   // 至少有头
{
    if (!HandleMessage(buffer)) break;                  // 半包返回 false 退出
}
return !protocol_error_;                                // 协议错误 → TcpConnection::Close
~~~

`HandleMessage` 内部两道防护（[SigConnection.cpp#L114-L133](../../ECloudAssistant/Net/SigConnection.cpp#L114)）：可读不足 4 字节返回 false 等待；`head->len < sizeof(packet_head)` 视为协议错误置位并返回 false——**没有这道防护，`Retrieve(0)` 会让外层 while 原地空转烧 CPU**。整帧合法时，处理函数只读 `Peek()` 指针，`buffer.Retrieve(head->len)` 统一在最后消费（[SigConnection.cpp#L186](../../ECloudAssistant/Net/SigConnection.cpp#L186)），处理期间游标不动，避免"读一半时游标指向已搬移内存"。

**内核缓冲和应用缓冲必须分清**：半包时 `recv` 已把字节从内核搬进 `BufferReader`，socket 本身已空，LT 不会再通知可读；等对端把剩余字节发来，新的 `EPOLLIN` 触发下一次 `HandleRead`，`recv` 把增量追加到 `writer_index_` 之后，循环继续。第 6 节 T1 在 Windows 回环上验证这条正常路径。

### 3.5 写事件：Append 之后的两次尝试

业务调用 `Send`（[TcpConnection.cpp#L65-L96](../../ENET/EdoyunNet/TcpConnection.cpp#L65)）的完整路径：

1. [普通 Send](../../ENET/EdoyunNet/TcpConnection.cpp#L65) 在锁内检查关闭状态。`Append` 失败时直接返回，接口为 void，调用者不能据此确认入队成功。500 包上限约束队列增长，关键指令仍需单独核对业务回执和重试机制。
2. 锁外调 `HandleWrite`（[TcpConnection.cpp#L180](../../ENET/EdoyunNet/TcpConnection.cpp#L180)）：锁内 `write_buffer_->Send(fd)`，`ret < 0`（EPIPE/ECONNRESET）置 `need_close`，**不持锁 Close**——Close 会执行用户回调，回调里再 Send 会自锁。
3. 队列空了且 Channel 还挂着 `EVENT_OUT` → `DisableWriting` + `UpdateChannel`（EPOLL_CTL_MOD，摘除对可写的监听）；还有余量则反向 `EnableWriting`。事件变更统一在**锁外**提交给调度器。

`EPOLLOUT` 的挂/摘是水平触发的必要配套：内核发送缓冲常态可写，若一直监听 `EPOLLOUT`，每轮 `epoll_wait` 都立即返回，主循环空转。规则一句话：**想写而写不出去才挂上；写完了立刻摘掉**。

### 3.6 定时器与跨线程任务

- `EventLoop::AddTimer` 固定挂 0 号调度器（[EventLoop.cpp#L33-L41](../../ENET/EdoyunNet/EventLoop.cpp#L33)），`AddTimer` 后 `Wakeup()` 写 eventfd 让阻塞中的 `epoll_wait` 立即醒来重算超时（不唤醒的话，新定时器要等到旧超时到期才被发现）。另看 Windows 端，`SigConnection` 在连接的调度器上安装的 5 秒心跳定时器（[SigConnection.cpp#L474-L508](../../ECloudAssistant/Net/SigConnection.cpp#L474)）还用 `weak_ptr` 捕获自己：连接销毁后回调 `lock()` 失败返回 false，定时器自动终止。
- `Post` 把 `std::function` 压进 `pending_tasks_` 后唤醒；`RunPendingTasks` 先 `swap` 走整队再在**锁外**逐个执行（[TaskScheduler.cpp#L56-L71](../../ENET/EdoyunNet/TaskScheduler.cpp#L56)），任务内部再 Post 不会自锁。它的典型用途是"从 GUI 线程把动作投递给 IO 线程"，与 Qt 的 `QueuedConnection` 解决同一类问题，只是队列归网络库管。

### 3.7 关闭：三条路径，一个出口

关闭入口有三条，全部收敛到 `TcpConnection::Close`：

|入口|触发|源码|
|---|---|---|
|读路径返回非正值|原始 recv 在请求长度非零时返回 0 表示有序关闭，错误通常为 −1。[BufferReader](../../ENET/EdoyunNet/BufferReader.cpp#L78) 还可能因缓冲区已满直接返回 −2|在 [HandleRead](../../ENET/EdoyunNet/TcpConnection.cpp#L145) 前检查剩余空间、是否实际调用 recv 及当次错误码，不能见 −2 就断言收到 RST|
|写错误|`send` 返回 EPIPE/ECONNRESET，或慢消费者被判罚|`HandleWrite` `ret < 0`、[SendStream](../../ENET/EdoyunNet/TcpConnection.cpp#L98)|
|主动断开|业务调 `DisConnect()`|[DisConnect](../../ENET/EdoyunNet/TcpConnection.cpp#L139) → Close|

`Close` 的顺序（[TcpConnection.cpp#L236](../../ENET/EdoyunNet/TcpConnection.cpp#L236)）：锁内把 `is_closed_` 翻转为 true（幂等闸门，重复 Close 直接返回）→ 锁外 `RemoveChannel`（从 epoll/select 摘除，**先摘再关 fd**，否则已关闭甚至被复用的 fd 还挂在事件表里）→ `closeCb_` → `disconnectCb_`。`disconnectCb_` 是 `TcpServer` 在建连时安装的 `RemoveConnection(fd)`，从连接表擦除表持有的一个强引用，回调参数等仍可能保活对象；引用归零后析构函数再 `RemoveChannel`（幂等）并 `::close(fd)`。

注意 **shutdown 与 close 的分工**：`SendStream` 判罚慢消费者时用 `shutdown(SHUT_RDWR)` 让对端立刻感知（第 5 节问题 E），fd 的最终回收仍靠析构里的 close；[TcpSocket::ShutdownWrite](../../ENET/EdoyunNet/TcpSocket.cpp#L153) 注释也强调 SHUT_WR 只关写方向，fd 还是要 close。

### 3.8 两份库的差异总表

|差异点|服务端 EdoyunNet|客户端 Net|影响|
|---|---|---|---|
|连接注册|[StartReading 延迟](../../ENET/EdoyunNet/TcpConnection.cpp#L23)|[构造函数内](../../ECloudAssistant/Net/TcpConnection.cpp#L22)|客户端保留了历史缺陷的前提条件，见问题 D|
|唤醒通道|eventfd 可打断等待|单次 select 请求至多 50 ms|两端回调耗时都会推迟任务执行|
|BufferWriter|[记账 pending_、AgeMs、MSG_NOSIGNAL、8MiB/2s 闸门](../../ENET/EdoyunNet/BufferWriter.cpp#L13)|仅包数上限，flag=0|慢消费者保护只在服务端媒体路径|
|MakeSpace 顺序|先扩容后紧凑|先紧凑后扩容|省内存 vs 少搬移，均正确|
|定时器回调内自删|返回 true 仍可能不断重排|[复查 ID](../../ECloudAssistant/Net/Timer.cpp#L68)|见问题 F|
|集合维护|epoll 增量更新|重建并备份 fd_set|Windows 忽略 nfds，见问题 B|

## 4. 完整案例：robot01 注册时，网络库看到了什么

**这是按源码构造的传输层案例**，字节布局来自[两端一致的包头定义](../../ECloudAssistant/UI/tool/defin.h#L58)（`#pragma pack(1)`，cmd 用 `uint16_t` 枚举，JOIN=5；id 数组 10 字节）。业务含义在第五章展开，这里只看字节和事件。假设 SigSvr 的 0 号调度器线程正阻塞在 `epoll_wait`，其 `events_` 里只剩一个 100ms 的周期巡检定时器。

|步|动作|网络库视角|字节数/关键值|
|---|---|---|---|
|1|RobotSim 建连|[ConnectLoop](../../ENET/RobotSim/RobotSigClient.cpp#L288) 走 [RobotPosix.cpp](../../ENET/RobotSim/RobotPosix.cpp#L9) 的 IPv4 阻塞 `::connect`。库中另有非阻塞建连接口，这条路径没有调用它|握手阶段应用数据 0 字节|
|2|SigSvr accept|`epoll_wait` 返回监听 fd IN → `OnAccept` → `accept4` 得 fd=11 → `OnConnect` → `SigConnection` 共享入表 → `StartReading` → `EPOLL_CTL_ADD`|`epoll_wait` 提前于巡检定时器返回|
|3|robot01 发 JOIN|[Join_body](../../ECloudAssistant/UI/tool/defin.h#L262) `len=14, cmd=5`，id="robot01"+3 个 NUL|14 字节：`0E 00 05 00` + `robot01\0\0\0`|
|4|服务端读|`epoll_wait` 返回 fd11 IN → `HandleRead`：BufferReader 初始 2048，`MakeSpace` 扩到 6144，`recv` 拿 14 → `writer=14`|`ReadableBytes=14`|
|5|拆帧|`OnRead` 循环：头 len=14 合法、可读 14 ≥ 14 → `HandleJion`（只读 Peek）→ `Retrieve(14)` → `RetrieveAll`，游标归零|reader=writer=0|
|6|回执|[JoinReply_body](../../ECloudAssistant/UI/tool/defin.h#L281) 在 ResultCode 为 4 字节时 `len=8, cmd=5, result=0` → `Send` → `Append` → `HandleWrite` → 一次 `send` 全出 → 队列空 → 仅已监听写事件时才取消|8 字节：`08 00 05 00 00 00 00 00`|
|7|心跳上线|RobotSim 约每 5 秒发送 [12 字节心跳](../../ECloudAssistant/UI/tool/defin.h#L502)，服务端收到后回应。另有 [100 ms 巡检](../../ENET/SigServer/SigServer.cpp#L75)，心跳检查另限频约 1 秒|请求和回应各 12 字节|
|8|观察对账|查服务端 sig.log 中的 [Join code=… count=…](../../ENET/SigServer/SigConnection.cpp#L576)，再对照机器人端回执|注册日志不能证明回执已到达|
|9|对端关闭|RobotSim 退出 → 服务端 `recv`=0 → `HandleRead` → `Close` → 摘 fd11 → `disconnectCb_` → 连接表擦除 → 析构 `close(fd)`|四态中的 `0`|

把第 3 步改成 6 + 8 字节。第一轮 6 ≥ 4，读出 len=14，6 < 14。内层 `HandleMessage` 返回 false 结束本轮拆包，外层 `OnRead` 返回 true 保持连接，读游标没动。第二轮追加 8，6 + 8 = 14，分派后消费 14。若只到 3 字节，连头都不读。用断点分别看两层返回值，能区分“等更多数据”和“关连接”。

### 现场网络案例：信令上线，视频为什么仍然连接失败

将单机演示拆到三台主机。假设机器人在车间，SigSvr 与 RtmpSvr 在机房，Qt 在控制室。单机时三者都能使用 127.0.0.1。拆开后，这个地址在每一台机器上都指向它自己。

1. [RosRobot 读取 sig_ip 和 sig_port](../../ENET/RobotSim/RosRobot.cpp#L25)，通过 [ConnectTcp](../../ENET/RobotSim/RobotPosix.cpp#L9)连接信令服务。当前这条路径用 inet_pton 解析 IPv4 文本。JOIN 成功只能说明这条连接走通。
2. [SigSvr 读取媒体基址](../../ENET/SigServer/main.cpp#L25)，[创建流时拼接设备码](../../ENET/SigServer/SigConnection.cpp#L953)。若仍下发 rtmp://127.0.0.1:1935/live/ros01，车端可能在自己的主机找媒体服务。[车端选址](../../ENET/RobotSim/RobotSigClient.cpp#L348)优先使用建议地址，仅为空时才从本机配置生成。
3. 对账时逐项记录信令对端、CREATESTREAM 建议地址、机器人实际发布地址、Qt 收到的播放地址。若地址错误，修正服务端提供的可达媒体基址，重新核对发布与播放两侧的结果。若地址一致且已有发布成功，再查首个可解码帧与绘制。

**验证边界。** 本章回环实验覆盖单机 TCP 行为，跨主机路由、无线链路抖动和两侧的媒体可达性要另做部署验证。没有真实网络测量时，不把断流归因于某个丢包率。

## 5. 实际问题与解决方案

### 问题 A · 事件循环把一个核跑满（100% CPU）

- **故障现象**　演示环境下某服务进程 `top` 显示单个线程 99% CPU，连接数越多越明显；功能正常但机器发烫。
- **产生原因**　历史实现里 `select` 以固定 `{0,0}` 超时调用（非阻塞轮询）、`epoll_wait` 以 0 超时调用：主循环"定时器检查 → 立即返回的等待 → 任务检查"变成纯自旋。LT 语义放大了它：未消费的读事件每轮都返回。
- **涉及的源码**　当前修复见 [SelectTaskScheduler.cpp#L122-L127](../../ECloudAssistant/Net/SelectTaskScheduler.cpp#L122)（注释明确记录原实现是 `{0,0}`）与 [EpollTaskScheduler.cpp#L98-L102](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L98)（"不再用 0 超时跑满整个 CPU 核"）；超时来源是 [GetPollTimeout](../../ENET/EdoyunNet/TaskScheduler.cpp#L73)。
- **复现设计**　在隔离的调试构建观察空闲循环，比较等待参数为 0 与正常超时时的每秒调用次数和 CPU。见[历史记录](../../开发问题记录.md#L185)，本轮未做 CPU 对比。
- **如何定位**　`top -H` 找到高占用线程；`perf top`/VTune 显示热点在 `select`/`epoll_wait` 或其紧邻循环；确认"功能正常但 CPU 高"以排除业务死循环。
- **如何解决**　等待时长按第 2.3 节公式取自定时器表；无定时器无限等（服务端）或 50ms 兜底（客户端，因无 eventfd）。
- **原因**　等待能让出 CPU，有限等待为无唤醒通道的循环提供重新检查任务的机会。
- **验证**　固定负载同时采集 CPU 和任务延迟分布。T6/T7 只检查基本调度。
- **如何避免**　代码评审把"poll/select 超时为 0"当红旗；新增分支时先问"这个线程空闲时睡在哪"。

### 问题 B · 关闭一条连接后其他连接无响应

- **现象与证据**　若多个窗口一起停收，先确认是否共享同一个调度器。源码重算 maxfd_，但 Winsock 忽略 nfds，不能从这个改动反推历史根因。
- **复现**　T5 按顺序建三条回声连接，记录服务端三条已接受连接的句柄。对数值最大者的对端半关闭，确认 EOF，再检查另外两条和新连接。数值最大只是选样条件，不包括监听句柄。
- **定位**　在 [RemoveChannel](../../ECloudAssistant/Net/SelectTaskScheduler.cpp#L44) 看擦除和 reset 标志，在[重建分支](../../ECloudAssistant/Net/SelectTaskScheduler.cpp#L76)比对通道表、三组备份与本轮工作集。若 select 报错，立即查看 WSAGetLastError。若返回就绪但未分发，再核对回调及连接生命周期。
- **修复与原理**　若证实备份残留，移除通道时使备份失效，在下一轮由存活通道重建，并在关闭前摘除监听。工作集会被 select 改写，直接复用它会漏掉上轮未就绪的连接。
- **验证和预防**　保留 T5 回归，分别记录 removed 和 fresh。只有 reused=1 才观察到同值复用，即使相等也要检查回声归属。单轮通过不能证明所有并发关闭时序正确。


### 问题 C · 半包触发的原地死循环

- **故障现象**　单个连接的解析把 IO 线程跑满，其他连接饿死；日志里同一连接反复出现同一条半包痕迹。
- **产生原因**　半包未消费却按“仍有字节”继续循环，会原地空转。长度为 0 时 Retrieve(0) 同样没有进展。长度 1～3 虽能推进，却连包头都容不下，会破坏对齐。
- **涉及的源码**　客户端 [SigConnection::OnRead](../../ECloudAssistant/Net/SigConnection.cpp#L89) 注释记录了原 `while(ReadableBytes() > 0)` 写法；[HandleMessage#L123-L128](../../ECloudAssistant/Net/SigConnection.cpp#L123) 的 `len < sizeof(packet_head)` 防护注释点名 `Retrieve(0)` 死循环；服务端同构实现在 [SigConnection.cpp#L382-L400](../../ENET/SigServer/SigConnection.cpp#L382)。
- **复现**　用 T1 观察半包等待，T3 检查教学解析器拒绝 len=1。后者不验证零长度旧实现。
- **如何定位**　`perf`/`gdb attach` 看 IO 线程栈，落在 `OnRead`↔`HandleMessage` 之间；打印 `ReadableBytes()` 与 `head->len` 观察是否长期不变。
- **如何解决**　循环条件改为"**至少有完整头**才继续"（`>= sizeof(packet_head)`），长度不足头直接退出等下一次数据；`len` 非法置 `protocol_error_` 返回 false 由库断连。
- **原理**　完整帧至少消费 4 字节，半包结束本轮循环，非法长度断开。每轮都有进展或退出。
- **解决后如何验证**　T3（非法长度 → 服务端主动断连、客户端读到 EOF）；模糊测试可加"随机 2~8 字节随机内容灌入，断言服务不断连或按协议断连、CPU 无尖峰"。
- **如何避免**　任何 `while` + 缓冲区消费的循环，自检三问：每轮游标是否至少前进？前进不动时谁负责退出？长度字段可信吗？

### 问题 D · 新连接偶发 `std::bad_weak_ptr`

- **故障现象与证据类型**　历史联调中 RTMP 服务在新连接握手时偶发退出，服务端日志出现 `std::bad_weak_ptr`（[旧开发记录第 56 项](../../开发问题记录.md#L510)，历史现象，本轮未复现）。
- **产生原因**　旧版 `TcpConnection` 在**构造函数里**就把连接注册进 epoll。I/O 线程可能在 `make_shared` 尚未把所有权交接、业务回调尚未安装时就触发读回调，回调内部 `shared_from_this()` 失败抛异常。
- **涉及的源码**　服务端已修复：注册移入 [StartReading](../../ENET/EdoyunNet/TcpConnection.cpp#L23)，由 [TcpServer 构造回调](../../ENET/EdoyunNet/TcpServer.cpp#L11)按"创建共享连接 → 入表 → 装断开回调 → StartReading"顺序执行；Channel 回调全部改用 [weak_ptr 捕获](../../ENET/EdoyunNet/TcpConnection.cpp#L27)。**客户端副本仍在构造函数注册**（[Net/TcpConnection.cpp#L22](../../ECloudAssistant/Net/TcpConnection.cpp#L22)），保留着同类风险的前提条件——当前实际连接（如 [RemoteManager::Init](../../ECloudAssistant/UI/center/RemoteManager.cpp#L55)）在 `reset()` 赋值前 fd 上通常无数据，风险未观察到，属于"当前源码不一致、待对齐"项。
- **定位与复现设计**　在 Linux 隔离调试进程对比构造、安装回调、StartReading 和首次可读的先后。第 6 节使用 Windows 库，不能证明 Linux 注册时序。
- **如何解决**　注册后移；回调经 weak_ptr 二次获取强引用。
- **为什么这样解决**　把"对象可用"的判定从"构造完成"收紧为"共享所有权 + 回调就绪 + 已注册"三者齐备，时序由唯一的启动函数保证。
- **解决后如何验证**　旧记录记载修复后完成三轮跨进程联调；建议把"连接建立竞态"固化为回归（数据先于 StartReading 到达）。
- **如何避免**　构造函数不做会被外部并发观察到的注册动作；`enable_shared_from_this` 对象在 `shared_ptr` 接管前禁止触发任何会调它的路径。

### 问题 E · 慢消费者把服务端内存和延迟拖垮

- **故障现象**　某观看窗口网络变差后，服务端发送队列无限增长（内存上涨），其他观众帧龄同步变老。
- **产生原因**　发送是异步记账的：应用把包挂进队列就算发送成功，真正卡住的是内核缓冲和队列。只限包数不限字节、不限等待时长时，大帧 + 慢连接仍能积压出天文数字。
- **涉及的源码**　[SendStream](../../ENET/EdoyunNet/TcpConnection.cpp#L98)：入队前检查 `pending + size > 8MiB`、最老包排队 `AgeMs() > 2000`、或 `Append` 失败，三者任一命中即打印 `slow_consumer` JSON 行（含 fd、积压字节、排队毫秒、包数）并 `shutdown(SHUT_RDWR)`；记账本体在 [BufferWriter.cpp#L13-L51](../../ENET/EdoyunNet/BufferWriter.cpp#L13)（`pending_` 只统计未发出字节，短写按实际发送量扣减）。
- **如何复现**　用测试脚本向服务端订阅后不 `recv`（ENET/tests 的媒体回归即按"本地套接字模拟停止读取的订阅者"设计，见[旧开发记录第 63 项](../../开发问题记录.md#L567)）。
- **如何定位**　grep `slow_consumer`；对照该 fd 的积压字节与队列包数曲线。
- **如何解决**　按连接双限（字节 + 时间）+ 超限断开，由事件循环完成清理（shutdown 后 EOF 走问题 A 前文的 Close 路径）。
- **为什么这样解决**　丢帧保命优于保活一个拖累全体的连接；且断开发生在"入队检查"这一单点，无需巡检定时器。注意源码注释的限制：没有新包时不会主动巡检，2 秒不是端到端延迟上限。
- **解决后如何验证**　慢订阅者被断开、其他订阅者帧龄不受影响的回归（第 11 章媒体分发章节复测）。
- **如何避免**　新增长期队列前先回答三件事：字节上限、时间上限、触顶动作。

### 问题 F · 定时器回调里移除自己，为什么又触发了

- **现象**　[生命周期实验](../实践/lifecycle_demo.cpp#L91)第一次回调删除自身却返回 true，第二次才返回 false。输出 callbacks=2。
- **原因与定位**　跟入 [服务端 TimerQueue](../../ENET/EdoyunNet/Timer.cpp#L63)，观察按 ID 查找的 timers_ 与按时间排序的 events_。执行回调前已取走到期事件。回调删除 ID 后，重复分支仍将事件重新插入时间表。若每次都返回 true，可能一直重排。
- **解决**　明确终止时返回 false。若改库，参考 [Windows 复查](../../ECloudAssistant/Net/Timer.cpp#L68)，在锁内确认 ID 仍有效再排期，避免撤销后复活。
- **回归**　分别测派发前删除、回调自删并返回 true、正常重复。改库后自删应只执行一次，原实验的观察值也需同步调整。

## 6. 测试、调试和可重复实验

### 6.1 本轮已执行：用客户端库构建真实 mini-Reactor

先分清线格式。实验的 `PutHead` 使用大端，长度 9 写作 `00 09`，项目打包结构体在当前小端平台上写作 `09 00`。实验验证拆帧流程，不能直接给 SigSvr 发这些教学帧。打开 [reactor_demo.cpp](../实践/reactor_demo.cpp)。它把客户端网络库的 10 个源文件原样编译进一个测试程序：真实 `select` 循环、真实 `BufferReader/Writer`、真实 loopback socket——不是教学模型。在项目根目录用 PowerShell 执行：

~~~powershell
$src = @(
  'ECloudAssistant/Net/EventLoop.cpp','ECloudAssistant/Net/TaskScheduler.cpp',
  'ECloudAssistant/Net/SelectTaskScheduler.cpp','ECloudAssistant/Net/Timer.cpp',
  'ECloudAssistant/Net/BufferReader.cpp','ECloudAssistant/Net/BufferWriter.cpp',
  'ECloudAssistant/Net/TcpConnection.cpp','ECloudAssistant/Net/TcpSocket.cpp',
  'ECloudAssistant/Net/TcpServer.cpp','ECloudAssistant/Net/Acceptor.cpp')
$exe = "docs/reactor-demo-$([guid]::NewGuid().ToString('N')).exe"
g++ -std=c++14 -static @src "docs/实践/reactor_demo.cpp" -o $exe -lws2_32
if ($LASTEXITCODE -ne 0) { throw "编译失败" }
& ".\$exe"
if ($LASTEXITCODE -ne 0) { throw "验算失败" }
Remove-Item -LiteralPath $exe
~~~

2026-12-17 修订复测，MinGW g++ 16.2.0 静态链接，Windows 本机回环连续三轮 T1～T8 均 PASS。若见 WSA=10013，先确认执行环境允许回环连接。若启动返回 0xC0000135，检查动态运行库或使用上述静态构建。两者都不能当作解析错误。

|测试|输入|本次结果|证据范围|
|---|---|---|---|
|T1 半包等待|先发 4 字节头（len=9），观察到 half_waits 后补 5 字节正文|`half_waits=1, frames=0→1`；回复帧 len=6 且正文 "OK"|真实 select 循环 + 真实游标|
|T2 连发|一次发送两个 6 字节帧|两条回复均长 6，本次 sticky_max=2|允许分多次回调，单次拆两帧是观察结果|
|T3 非法长度|发送 `len=1` 帧|`protocol_errors=1`，服务端断连，客户端 recv=0|`Close` 链路真实执行|
|T4 主动关闭|先收完回声，再 DisConnect 并释放测试引用|recv 必须为 0|错误返回不能当作 EOF|
|T5 连接移除|移除三条中的最大服务端句柄，余下两条和新连接均检查回声|三轮分别 356→360、356→352、352→356|均未观察到同值复用|
|T6 定时器|80ms 重复 / 50ms 单次 / 移除|300ms 后观测 tick=3（断言范围 2～6）；单次恰好 1 次；移除后 0 次|`GetPollTimeout` 50ms 兜底下的调度|
|T7 跨线程 Post|用 steady_clock 从投递前计至回调开始，WaitFor 等待预算 500 ms|30805、31174、15273 微秒|三个样本，不能推断最大延迟|
|T8 读游标|读满 6000 后消费 5120|三轮均两次有效读，size=10240，剩余 880 字节逐字节一致，空闲 −1、EOF 0|断言内容与进度，允许不同分段|

**实验插曲（保留为教学点）**：测试辅助函数第一版只消费 4 字节帧头不消费正文，第二条回复读到的是上一帧残留的正文字节（0x4F4B="OK"）导致断言失败。这正是"读游标必须按帧完整消费"的反例——与服务端 `HandleMessage` 把 `Retrieve` 统一放在处理之后的动机一致。

**范围限制**：实验覆盖客户端 select 分支；Linux epoll/eventfd 分支在 Windows 不可运行，本章为静态阅读，跨进程证据引用[旧记录第 67 项](../../开发问题记录.md#L596)的 `epoll_handoff_test.cpp`（8 项 CTest 通过），未在本轮重跑。T8 未覆盖 16MB 缓冲上限（需 16MB 慢速灌入，成本高且逻辑同"space==0 → −2"）。

### 6.2 按连接与线程设置断点

|断点|观察变量|建议先回答的问题|
|---|---|---|
|[TaskScheduler::Start](../../ENET/EdoyunNet/TaskScheduler.cpp#L18)|is_shutdown_、本轮是否执行了任务|这一轮睡在 HandleEvent 里多久？|
|[EpollTaskScheduler::HandleEvent](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L102)|num_events、events[n].data.fd、timeout|唤醒我的到底是连接还是 eventfd？|
|[Acceptor::OnAccept](../../ENET/EdoyunNet/Acceptor.cpp#L81)|本轮 accept 次数、errno|一次事件里来了几个连接？|
|[TcpConnection::HandleRead](../../ENET/EdoyunNet/TcpConnection.cpp#L154)|ret、ReadableBytes()|四态返回值是哪一个？为什么？|
|[SigConnection::HandleMessage](../../ECloudAssistant/Net/SigConnection.cpp#L114)|head->len、head->cmd|这是半包、粘包还是协议错误？|
|[TcpConnection::HandleWrite](../../ENET/EdoyunNet/TcpConnection.cpp#L192)|Send 返回值、writeIndex、队列包数|发生短写了吗？EPOLLOUT 挂上还是摘了？|
|[BufferReader::Retrieve](../../ENET/EdoyunNet/BufferReader.cpp#L29)|reader_index_、是否触发 memmove|读指针过半了吗？|
|[TcpConnection::Close](../../ENET/EdoyunNet/TcpConnection.cpp#L236)|is_closed_ 已是 true?|谁先到：EOF、写错误还是主动断开？|

调试要点：IO 线程断点会让所有连接同时停住，联调时优先用日志（`slow_consumer` JSON 行、客户端 `[Sig]` 前缀日志）；Release 构建下游标变量可能被优化，需要值时用 Debug。

### 6.3 日志与观测点

- 服务端连接级：`TcpServer::Start` 的 `ret`（监听结果）；基类 `OnMessage` 的 `[recv fd=]` 仅在未被派生类覆盖时输出（见第 4 节步 8 的提醒）。
- 慢消费者：`{"event":"slow_consumer","fd":...,"pending_bytes":...,"queue_ms":...,"packets":...}`，一行含定位问题 E 所需的全部数值。
- 客户端：`[Sig]` 前缀的 JOIN/心跳/设备列表日志；`qWarning` 级别的 JOIN 失败与心跳超时。
- epollctl 失败：`EEXIST/ENOENT` 视为并发竞争静默（[EpollTaskScheduler.cpp#L158-L164](../../ENET/EdoyunNet/EpollTaskScheduler.cpp#L158)），其余 `epoll_ctl failed` 带操作码与 errno。

### 6.4 回归清单

|用例|通过条件|本轮证据|
|---|---|---|
|半包两段到达|等待期不解析不消费，补齐后单帧解析|T1 通过|
|连续两帧|两次正确长度的回复|T2 通过，本次还观察到单回调拆两帧|
|非法长度/垃圾字节|协议断连而非死循环|T3 通过（ fuzz 未做，列入待办）|
|服务端主动断开|读完回复后收到 EOF|T4 通过|
|移除连接|存量和新连接都有回复|T5 通过，同值复用未覆盖|
|定时器三类|重复/单次/移除行为符合预期|T6 通过|
|跨线程投递|任务执行并记录等待时间|T7 通过|
|游标推进|剩余内容一致，空闲和 EOF 可区分|T8 通过|
|epoll 分支跨进程|accept→JOIN→心跳→关闭|静态阅读 + 历史联调记录，未重跑|
|慢消费者判罚|8MiB/2s 触发 slow_consumer 且他人不受影响|源码推演，第 11 章复测|

## 7. 简历与面试准备

**这章对应简历哪里？** 学习指南把本章与第 11 章共同映射到"**服务并发模型**"：面试里"你的服务端怎么做到并发"的答案，落地就是本章的 EventLoop/TaskScheduler/Channel/TcpConnection 四层。注意区分个人贡献与库理解：两份网络库的演进历史（维护监听集合、修注册时序、加慢消费者闸门）能证明工程判断力，但"我设计了这套 Reactor"需要另有提交记录支撑。媒体相关的发送路径（SendStream/SendAndFlush）在第 10、11 章展开。

### 一分钟回答

“我会先区分两个进程。[SigSvr](../../ENET/SigServer/main.cpp#L42) 建一个调度器，是单 Reactor。[RtmpSvr](../../ENET/RtmpServer/main.cpp#L65) 建两个调度器，各有自己的线程和 epoll。0 号负责 accept，也参与连接轮询分配。连接归属的调度器串行分派就绪回调，其他线程仍可能直接调用 Send。接收端按长度拆帧，发送端处理短写和积压。Windows 使用 select，给单次等待设上限以便检查任务。谈并发能力时还要给出回调耗时、活跃连接数和积压数据。”

### 高频追问

|面试官|回答要点|
|---|---|
|select 和 epoll 的差异？|Winsock 每轮准备集合并扫描分派，容量受 FD_SETSIZE 限制。epoll 增量维护关注项，应用遍历返回的就绪项。|
|水平触发如何处理半包？|内核仍可读时可再次报告。已进入应用缓冲的半包要保留，等新字节到达再拼。ET 通常要求非阻塞读到 EAGAIN。|
|为什么 accept 放 0 号调度器？|多个调度器线程竞争同一个监听 fd 会惊群（都醒来只有一个拿到连接）。单线程 accept 后用轮询把新连接分给各调度器（[GetTaskSchduler](../../ENET/EdoyunNet/EventLoop.cpp#L15)），accept 不再是瓶颈时这是最简单的正确方案。|
|同一连接的回调都在同一线程吗？|调度器串行派发自己管理的就绪事件。但[发送路径](../../ENET/EdoyunNet/TcpConnection.cpp#L98)释放队列锁后可直接调用 HandleWrite。给入队、写出和出错回调记录线程 ID，可能看到发布线程直接参与。检查并发时要分别标出队列锁、连接状态和关闭路径。|
|半包粘包你是怎么处理的？|长度前缀 + 两段式：可读 ≥4 字节才读头，可读 < len 就退出等下次事件；len < 4 视为协议错误断连。历史版本在半包时原地死循环、在 len 非法时 Retrieve(0) 空转，这两道防护都有事故注释。|
|发送失败/发不完怎么办？|短写记 writeIndex 下次续发；EAGAIN 挂 EPOLLOUT 等可写，写完摘掉；真错误（EPIPE）不持锁 Close。积压侧用 500 包队列上限 + SendStream 的 8MiB/2s 双限，触顶打印 slow_consumer 并 shutdown，让事件循环走正常清理。|
|50 ms 能保证任务准时吗？|只能限制传给 select 的等待时间。前序回调、队列和线程调度也会引入延迟。|
|TCP_NODELAY 有什么用？|有未确认数据时，Nagle 可能推迟后续小包。禁用它可以减少这部分等待，无法消除发送积压和重传。核对[套接字选项](../../ENET/EdoyunNet/TcpSocket.cpp#L45)时还应检查设置返回值与实际选项。|
|怎么判断连接失效？|分开取证有序关闭、系统错误、应用心跳超时。若判断为超过 15 秒，还要等巡检实际执行，不能承诺第 15000 ms 必断。内核保活周期另查目标系统配置。|

### 压力题与设计取舍

**问：如果让你把这套库换成 IOCP/io_uring，改动面多大？**  
可以复用业务协议。完成通知需要让请求和缓冲区一直活到完成或取消，重审短写续投、关闭后迟到的回调、乱序完成与线程归属。只改等待函数会留下生命周期问题。迁移前用两个未完成写请求加一次关闭，验证每个请求恰好回收一次且不再访问已销毁连接。

**问：这套模型一个 IO 线程被业务回调卡住会怎样？**  
该调度器上所有连接的读、心跳、定时器全部停摆——RtmpSvr 曾因会话内同步写盘踩过同类问题（第 11 章的 AsyncRecorder 改造）。缓解手段：回调内只做入队、重活投给工作线程；监控每轮 HandleEvent 的耗时。当前库没有"回调耗时"统计，这是可指出的不足。

**问：你说"半包不会丢字节"，怎么证明？**  
三层证据：源码层，HandleRead 先 recv 入缓冲再回调，半包只退出不消费（本章 3.4）；实验层，T1 的 4+5 分段注入与 T2 的 12 字节粘包；反证层，T3 证明非法输入走断连而非吞字节。还可以现场口算第 4 节的 6+8 半包推演。

**问：这套库现在最大的技术债是什么？**  
两份副本漂移：StartReading 修复、MakeSpace 顺序、定时器重入防护、慢消费者闸门都只存在于一侧，问题 D 与 F 已列出具体条目。短期靠差异表与回归清单看住；长期方向是抽公共核心（缓冲与拆帧），平台相关的调度器各自实现。

### 合上代码后的自测

- [ ] 画出调度器主循环三步，说明每步的输入输出与"睡多久"的公式。
- [ ] 解释 Channel 事件枚举为什么必须与 EPOLL* 常量逐位一致，以及本项目为何是 LT。
- [ ] 手推 6000 字节灌入 BufferReader 的一种可能的六步游标表（size 2048→6144→10240，4096+1904，紧凑后 880）。
- [ ] 解释 `events_` 的 key 为什么是 pair<时间戳,id>，以及去掉 id 会发生什么。
- [ ] 从字段算出 JOIN 14 字节、JoinReply 8 字节、心跳 12 字节，并说明 pack(1) 的作用。
- [ ] 说清发送路径上 EPOLLOUT 何时挂、何时摘，以及"持锁 Close"为什么是自锁。
- [ ] 复述三条关闭路径如何收敛到 Close，fd 何时真正被 close。
- [ ] 指出两份库至少四处差异及各自影响（注册时机、唤醒、BufferWriter 记账、定时器防护）。
- [ ] 运行 reactor_demo，向别人解释 T3 为什么要断连、T8 紧凑为什么内容不串位。
- [ ] 说明实验插曲"只读头不读正文"错位现象，与业务侧统一 Retrieve 的对应关系。

---

下一章进入信令协议本身：一个完整包被 `HandleMessage` 分派之后，JOIN 的服务端去重、断线宽限与订阅恢复如何进行。

[上一章 · 登录、服务选择与设备身份](03-登录、服务选择与设备身份.md) · [课程目录](../项目学习指南.md) · [下一章 · 信令拆包与重连](05-信令拆包与重连.md)
