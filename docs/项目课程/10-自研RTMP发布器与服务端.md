# 10 · 自研 RTMP 发布器与服务端

[上一章 · 视频采集、像素格式与 H.264 编码](09-视频采集、像素格式与H264编码.md) · [课程目录](../项目学习指南.md) · [下一章 · 一对多分发、慢消费者与内存管理](11-一对多分发、慢消费者与内存管理.md)

车间巡检时，控制室选中了 ros01，信令返回 `rtmp://127.0.0.1:1935/live/ros01`。机器人打印了 publish，控制室没有图。此时要先判断，机器人是刚发出申请，还是已经拿到了这条流的发布权？如果两台工控机先后用同一个设备码，谁能往这个地址写？第 7 节会在本机跑出这两种结果。回环地址只用于教学，跨主机需要实际可达的媒体地址。

本章分三遍学。第一遍用 1～3 节讲清一次协商；第二遍边读 4～6 节边手拆字节；第三遍用 7～9 节跑实验、做排障和模拟面试。先准备两种颜色的笔，一种标出本次收到的字节，另一种标出从上一次消息继承的字段。

> **先记住实现边界。** 两端接收代码都处理 fmt 0、1、2、3。当前两端的 CreateChunk 都用 0 起头、3 续传。本章还在两套实现中复现了一种新消息时间戳差异。不要将“四种格式的解析分支”讲成“发送端已自适应选择全部格式”。

## 1. 谁和谁在通信

### 1.1 把信令、编码、发布和播放分开

~~~mermaid
flowchart LR
    V[控制端] -->|请求观看| S[SigSvr]
    S -->|CREATESTREAM| R[RobotSigClient]
    R --> P[RobotCameraPusher]
    F[FFmpeg 输出 AVPacket] --> P
    P --> U[RtmpPublisher]
    U --> C[发布侧 RtmpConnection]
    C <-->|TCP 上的 RTMP| D[服务侧 RtmpConnection]
    D --> M[RtmpSession]
    M --> W[播放连接]
    W -->|RTMP| A[客户端 FFmpeg 解封装]
    M --> L[按配置录像]
~~~

- [信令回地址](../../ENET/RobotSim/RobotSigClient.cpp#L346)解决“看哪一路”。[第九章的编码器](../../ENET/RobotSim/RobotCameraPusher.cpp#L337)解决“像素如何压缩”。两者都没有定义 TCP 上一段字节何时算完整的视频消息。
- [RobotRtmp 构建清单](../../ENET/RobotSim/CMakeLists.txt#L11)直接编译 ECloudAssistant/Pusher/rtmp 下的五个源文件，定义 ENET_PUBLISHER 并链接 EdoyunNet。虽然源文件在客户端目录，机器人程序实际用到了它们。发布端的 FFmpeg 负责编码，这条网络发送路径由项目代码完成。
- [RtmpSvr 入口](../../ENET/RtmpServer/main.cpp#L65)创建事件循环、配置出块大小、可选录像和事件回调。它使用 ENET/RtmpServer 下另一套同名类。两边有相似代码，但不是同一份编译单元。改动或测试一边不能推定另一边相同。
- [控制端打开媒体输入](../../ECloudAssistant/Codec/AVDEMuxer.cpp#L494)调用 avformat_open_input。简历中的“收发”可以由项目发布端、服务端收流与向播放连接发流来解释。不能由此推出控制端也手写了一套 RTMP 拉流器。

|问题|发布端先看|服务端先看|
|---|---|---|
|TCP 连上以后谁开口|[OpenUrl](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L195)、[Handshake](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L159)|[OnRead](../../ENET/RtmpServer/RtmpConnection.cpp#L73)、[握手解析](../../ENET/RtmpServer/RtmpHandshake.cpp#L14)|
|谁决定下一条命令|[HandleResult](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L245)、[HandleOnStatus](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L278)|[HandleInvoke](../../ENET/RtmpServer/RtmpConnection.cpp#L166)、[HandlePublish](../../ENET/RtmpServer/RtmpConnection.cpp#L402)|
|如何恢复消息|[发布侧 RtmpChunk](../../ECloudAssistant/Pusher/rtmp/RtmpChunk.cpp#L17)|[服务侧 RtmpChunk](../../ENET/RtmpServer/RtmpChunk.cpp#L18)、[每条消息保存什么](../../ENET/RtmpServer/RtmpMessage.h#L16)|
|谁管理同一路流|[发布状态](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.h#L15)|[按路径找会话](../../ENET/RtmpServer/RtmpServer.cpp#L57)、[登记连接](../../ENET/RtmpServer/RtmpSession.cpp#L82)|

### 1.2 先分清五个标识

以一次新连接为例。下表的消息流 ID 取 1 用于手算，运行时应读 createStream 的结果。

|标识|例值|作用域和用途|
|---|---|---|
|业务设备码|ros01|信令选设备。本例也用它作流名|
|应用与流路径|live、/live/ros01|服务端查会话的键。两条 TCP 连接可以请求同一路径|
|AMF 事务号|1、2、3|本连接内依次编码 connect、createStream、publish。不是媒体帧号|
|Message Stream ID，简称 MSID|建流前 0，建流后示例 1|消息属于哪条逻辑流，完整块头里用四字节小端表示|
|Chunk Stream ID，简称 CSID|控制 2、命令 3、音频 4、视频 5、数据 6|本方向上选择哪份块头历史和未完成消息，见[项目常量](../../ECloudAssistant/Pusher/rtmp/rtmp.h#L29)|

一个视频消息可以同时拥有 MSID=1、CSID=5、type_id=9。9 代表视频消息类型，和前两项也不是同一个字段。同一连接上，两个方向的解析状态互相独立。不同连接都用 CSID=5 并不会把两台机器人的视频拼在一起。

## 2. 从 TCP 到发布确认

### 2.1 逐步走一遍连接生命周期

1. [ParseRtmpUrl](../../ECloudAssistant/Pusher/rtmp/rtmp.h#L89)检查 rtmp://，拆 ip、port 和路径。省略端口取 1935，再从 /live/ros01 拆出 app_=live、stream_name_=ros01。只有 /live 时拆不出两项。这里按项目支持的简单地址读，不把它当通用 URL 解析器。
2. [OpenUrl](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L195)先解析地址，再断开已有连接，创建 TcpSocket。ENET_PUBLISHER 分支把上层的 1500 传给 Connect。开头的 (void)msec 不会取消后面宏分支对参数的使用。另一编译分支调用不带这个参数的重载。
3. [移交描述符](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L225)用 socket.Release()。局部 TcpSocket 离开作用域时不再拥有这个 fd。源码注释记录过用 GetSocket 造成提前关闭的历史问题。当前实现已采用所有权转移，不能把历史现象描述成当前必现问题。
4. [发布连接构造](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L13)保存配置和解析器，安装读、关闭回调。机器人路径在创建共享对象后 StartReading，再发 C0C1。[OpenUrl 返回 0](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L230)时，远端可以还没有回过任何字节。
5. [上层等待](../../ENET/RobotSim/RobotCameraPusher.cpp#L263)轮询连接和原子发布标志，每轮约 5 ms，另有 3 秒截止时间。失败进入清理。回调线程驱动协议进度，推流线程等待后才取帧。若在负责读回调的同一执行线程里同步等回执，就可能让推进状态所需的回调无法执行。

### 2.2 简单握手，为什么是 1537、3073、1536

把握手看成媒体协议的开场。双方在进入块解析前先确认版本并交换规定长度的数据。下图只表示协议顺序，TCP 可以把箭头拆开或合在一次 read 中。

~~~mermaid
sequenceDiagram
    participant P as 机器人发布端
    participant S as RtmpSvr
    P->>S: C0 + C1 共 1537 字节
    S->>P: S0 + S1 + S2 共 3073 字节
    P->>S: C2 共 1536 字节
    P->>S: Set Chunk Size 4096
    P->>S: connect / 事务 1 / app=live
    S->>P: 确认窗口、对端带宽、Set Chunk Size 60000
    S->>P: _result / NetConnection.Connect.Success
    P->>S: createStream / 事务 2
    S->>P: _result / 消息流 ID
    P->>S: publish / 事务 3 / ros01
    S->>P: onStatus / NetStream.Publish.Start
    P->>S: 元数据、AVC 序列头、首个 IDR 样本
~~~

|步骤|当前代码写什么、读什么|半包时怎样处理|
|---|---|---|
|[BuildC0C1](../../ECloudAssistant/Pusher/rtmp/RtmpHandshake.cpp#L83)|C0 为版本 03，C1 前 8 字节清零，后 1528 字节填随机数据，总计 1+8+1528|服务端[等待 1537 字节](../../ENET/RtmpServer/RtmpHandshake.cpp#L40)，不足时不移动读指针|
|[服务端响应](../../ENET/RtmpServer/RtmpHandshake.cpp#L53)|版本 3，S1 同样有 8 字节零和 1528 字节随机数据，S2 复制收到的 C1|切换到 HANDSHAKE_C2，尚不能处理命令|
|[发布侧解析](../../ECloudAssistant/Pusher/rtmp/RtmpHandshake.cpp#L22)|等 3073 字节，检查版本，将 S1 复制为 C2，标记完成|发布端 [OnRead](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L41)先发返回数据，随后进入块和命令处理|
|[服务端收尾](../../ENET/RtmpServer/RtmpHandshake.cpp#L67)|消费 1536 字节 C2，切完成状态，本步没有应发数据|[检查剩余字节](../../ENET/RtmpServer/RtmpConnection.cpp#L92)，同批到达的块立即交给 HandleChunk|

双方合计 1537+3073+1536=6146 字节，不含 TCP/IP 开销。项目用的是简单回显，未在这两段逻辑里逐字节校验对方回显；握手完成也不代表设备身份已经验证。**Parse 的返回值是要发回的字节数**，最后一步返回 0 可以表示握手已经完成。判断进度要同时看 IsCompleted 和输入剩余量。稍后 RtmpChunk::Parse 返回的是消费字节数，别混用两套语义。

**手推半包。** 第一次收到 1536 字节，服务器仍缺 1，ReadableBytes 维持 1536。补到 1537 后响应 3073。最后假设 C2 后面紧跟 16 字节 Set Chunk Size，读缓冲共 1552。消费 1536 后剩 16，若直接清空会丢掉第一条控制消息。第 7 节用四字节标记 next 单独验证这个边界。

### 2.3 为什么两边的块大小不一样

[初始收、发块上限](../../ENET/RtmpServer/RtmpChunk.h#L48)均为 128。Set Chunk Size 消息的四字节大端正文说明“我接下来发出的块，最多带这么多正文”。它只改变接收方相应的输入上限。两个方向分别设置。

|方向|发送方设置和通告|接收方更新|
|---|---|---|
|机器人 → 服务端|[设为 4096](../../ENET/RobotSim/RobotCameraPusher.cpp#L262)，[写 00 00 10 00](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L367)|[服务端 SetInChunkSize](../../ENET/RtmpServer/RtmpConnection.cpp#L154)|
|服务端 → 机器人|[设为 60000](../../ENET/RtmpServer/main.cpp#L67)，[写 00 00 ea 60](../../ENET/RtmpServer/RtmpConnection.cpp#L585)|[发布侧 SetInChunkSize](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L120)|

以机器人发出的控制消息为例，`02 00 00 00 00 00 04 01 00 00 00 00 00 00 10 00`。02 是 CSID 2 的完整头，时间 0，正文长 4，类型 1，MSID 0，正文 0x1000=4096。消息总长 12+4=16。块大小不包含头，也不限制 TCP 单次 read 的大小。

[HandleConnect](../../ENET/RtmpServer/RtmpConnection.cpp#L348)还会发送[窗口和带宽消息](../../ENET/RtmpServer/RtmpConnection.cpp#L561)。[默认值](../../ENET/RtmpServer/rtmp.h#L130)都是 5000000，带宽消息另带一个值为 2 的限制类型字节。名称 SendAcknowlegement 容易让人以为是逐帧确认，实际发的是类型 5 的窗口大小。发布侧 [HandleMessage](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L112)在这里显式处理 INVOKE 和 SET_CHUNK_SIZE，不能从收到窗口配置推断已经实现完整的 RTMP 流量控制。

## 3. AMF0 和发布状态机

### 3.1 逐字节写出 publish

RTMP 头告诉接收者“里面有一条命令”，AMF0 让接收者分辨方法名、数字、空值、对象和参数。对照 [Publish](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L209) 和 [编码器](../../ECloudAssistant/Pusher/rtmp/amf.cpp#L166)。假设这是新连接上的第三条命令，流名 ros01。

~~~text
02 00 07 70 75 62 6c 69 73 68       字符串 publish
00 40 08 00 00 00 00 00 00          Number 3.0
05                                   Null
02 00 05 72 6f 73 30 31             字符串 ros01
~~~

1. [短字符串](../../ECloudAssistant/Pusher/rtmp/amf.cpp#L174)写 02、两字节大端长度和实际字节。publish 占 1+2+7=10，ros01 占 8。长度按编码后的字节数算。
2. [Number](../../ECloudAssistant/Pusher/rtmp/amf.cpp#L195)写 00 和 8 字节 double。3=1.5×2¹，符号 0，指数 1+1023=1024，尾数第一位为 1，得到 0x4008000000000000。当前实现按本地内存 7 到 0 号字节倒序输出，适用于本次小端环境。移植时需重新核对平台表示。
3. [空对象集合](../../ECloudAssistant/Pusher/rtmp/amf.cpp#L229)写 05。非空对象则写 03、属性和值、00 00 09。键名本身不加 02，例如 app=live 在对象内为 `00 03 61 70 70 02 00 04 6c 69 76 65`。属性集合用 [unordered_map](../../ECloudAssistant/Pusher/rtmp/amf.h#L76)，验证对象时不要假定固定的遍历次序。
4. 总长 10+9+1+8=28=0x1c。使用命令 CSID=3、时间 0、MSID=1，前置完整头 `03 00 00 00 00 00 1c 14 01 00 00 00`，合计 40 字节。0x14 为十进制 20，和视频类型 9 不同。
5. [服务端先解一个值](../../ENET/RtmpServer/RtmpConnection.cpp#L166)得到 publish，消费 10 字节，确认消息流后[继续解三个值](../../ENET/RtmpServer/RtmpConnection.cpp#L195)，取最后的字符串拼出 /live/ros01。实验实际核对了这 28 字节和 10+18 的消费位置。

### 3.2 两端如何互相推进

|发布端发送与状态|服务端动作|发布端继续条件|
|---|---|---|
|[Connect](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L170)，START_CONNECT，事务 1，MSID 0|[读取 app](../../ENET/RtmpServer/RtmpConnection.cpp#L348)，发控制消息和带 code 的 _result|[检查 Connect.Success](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L250)，再调用源码拼写为 CretaeStream 的函数|
|[CretaeStream](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L193)，事务 2，MSID 0|[HandleCreateStream](../../ENET/RtmpServer/RtmpConnection.cpp#L387)回 _result、事务号、Null、流 ID，再保存流 ID|[读到正数](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L263)写入 stream_id_ 后发 publish|
|[Publish](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L209)，事务 3，使用返回的 MSID|[检查路径和发布角色](../../ENET/RtmpServer/RtmpConnection.cpp#L402)，发 onStatus，数字为 0|[HandleOnStatus](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L283)只有看到 NetStream.Publish.Start 才置 is_publishing_=true|

发布端 [HandleInvoke](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L129)先单解方法名，再解余下字段。当前以 state_、方法名、code 和返回数字推进，未建立按事务号匹配并发请求的表。串行路径便于理解，但若增加并发命令，需要保存待响应事务、期限及预期返回类型。服务端流 ID 来自 [GetStreamId](../../ENET/RtmpServer/RtmpChunk.h#L36)，底层是[构造时递增的静态值](../../ENET/RtmpServer/RtmpChunk.cpp#L4)。不能当作路径的永久身份，也不要在测试中写死每次都分到 1。

### 3.3 同名发布、播放和关闭

- [HasPublisher](../../ENET/RtmpServer/RtmpServer.cpp#L126)发现已有发布者时构造 BadName。若前项未命中、当前连接却已是 START_PUBLISH，构造 BadConnection。两个检查有先后次序，不能只凭“重复请求”推断具体字符串。错误路径尝试发回状态后返回 false，远端可能只观察到关闭。
- 正常分支[取会话并发送应答](../../ENET/RtmpServer/RtmpConnection.cpp#L435)，再设状态、AddSink、发 publish.start 事件。[会话表](../../ENET/RtmpServer/RtmpServer.cpp#L57)用路径和弱引用索引，连接持有会话强引用。[AddSink](../../ENET/RtmpServer/RtmpSession.cpp#L82)在锁内登记发布者，重置旧元数据与参数集。检查占用和登记分散在不同调用，本章顺序实验不能证明同时竞争时的原子性。
- [HandlePlay](../../ENET/RtmpServer/RtmpConnection.cpp#L461)向播放连接依次发 Play.Reset、Play.Start、|RtmpSampleAccess，随后加入[对应会话](../../ENET/RtmpServer/RtmpConnection.cpp#L511)。成功加入只证明已建立播放关系，仍要等待可解码样本。第十一章再追踪分发与慢消费者。
- 发布端 [Close](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L396)断开连接。服务端 [OnClose](../../ENET/RtmpServer/RtmpConnection.cpp#L103)复用 [HandleDeleteStream](../../ENET/RtmpServer/RtmpConnection.cpp#L522)，移动出会话引用、移除连接、通知 stop、重置状态、清块历史。最后一个强引用释放才会销毁会话。有播放者留下时不能强求每次 publish.stop 都立刻跟 session.destroy。

## 4. 从视频消息拆到四种块头

### 4.1 为什么 TCP 之上还要分块

想象一张 9000 字节的关键图像和一条很短的控制消息同时待发。协议分块允许在完整块之间调度其他块流，使接收方能够分别重组。TCP 只保证有序字节流，一次 send 对应多少次 read 没有固定关系。RTMP 的分块边界要靠双方维护的状态判断。

这里还有一个工程细节。[发布端 CreateChunk](../../ECloudAssistant/Pusher/rtmp/RtmpChunk.cpp#L46)先把一条消息的所有块连续写进一个缓冲，再由 [SendRtmpChunks](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L419)整体交给网络层。当前调用不会主动在这条视频的两个块之间插入控制消息。协议允许交错、解析器能处理交错、发送调度器主动交错，是三种不同的能力。

~~~text
一条 RTMP Message = 时间戳、消息类型、MSID、总长、完整正文
一次线上 Chunk    = Basic Header + Message Header + 可选扩展时间戳 + 本块正文
一次 TCP read     = 可能不足一个头，也可能跨越多个块、多个消息
~~~

### 4.2 先看 Basic Header，再看 Message Header

[解析第一字节](../../ENET/RtmpServer/RtmpChunk.cpp#L116)。令 x 为无符号字节，则 `fmt=x>>6`，`q=x & 0x3f`。fmt 决定消息头继承规则，q 决定怎样读到真实 CSID。

|q|基本头长度|计算和例子|
|---|---:|---|
|2～63|1|0xc5=二进制 11000101，fmt=3，CSID=5|
|0|2|读下一字节 u，CSID=64+u。例如 00 00 表示 fmt 0、CSID 64|
|1|3|读低字节 u 和高字节 v，CSID=64+u+256v。例如 01 00 01 对应 320|

[项目生成函数](../../ENET/RtmpServer/RtmpChunk.cpp#L282)从 64+255=319 就选择三字节表示，因此 319 在此实现写作 01 ff 00。接收端也能按两字节 00 ff 算出同一个值。线上真实基本头长度要从字节判断。以下四种格式的长度**只计算消息头**，不含基本头或扩展时间戳。

|fmt|字节|本次提供|从同一 CSID 继承|
|---|---:|---|---|
|0|11|绝对时间 3、总长 3、类型 1、MSID 4|可独立开始一条消息|
|1|7|时间增量 3、总长 3、类型 1|MSID 和前一条绝对时间|
|2|3|时间增量 3|总长、类型、MSID 和前一条绝对时间|
|3|0|无普通消息头|续块沿用本条消息；新消息按前序上下文恢复增量|

[字段读取](../../ENET/RtmpServer/RtmpChunk.cpp#L177)中长度、时间按大端，MSID 按小端。以 MSID=0x01020304 为例，四字节为 04 03 02 01。别把 AMF 的 double、长度前缀、扩展 CSID、MSID 统一按一种字节序解释。协议依据可查 [Adobe RTMP 1.0 第 5.3 节](https://rtmp.veriskope.com/pdf/rtmp_specification_1.0.pdf#page=14)。

### 4.3 先手算一条短消息

人为将出块、入块正文上限都设为 4，视频 CSID=5，MSID=1，时间 80 ms，正文 ABCDEFGHIJ 共 10 字节。这里用 ASCII 便于逐字节追踪，不是可解码的 H.264。

~~~text
偏移  0     05 | 00 00 50 | 00 00 0a | 09 | 01 00 00 00 | 41 42 43 44
偏移 16     c5 | 45 46 47 48
偏移 21     c5 | 49 4a
~~~

- 0x50=80，0x0a=10。首头的长度字段填整条消息长度。首块占 1+11+4=16 字节。
- 第二块没有普通消息头，0xc5=3×64+5，占 1+4=5 字节。第三块只剩 2 个正文字节，占 3 字节。
- 接收端 [ParseChunkBody](../../ENET/RtmpServer/RtmpChunk.cpp#L251)每次取 `min(总长−index, in_chunk_size_)`，所以 index 依次为 4、8、10。返回解析头状态意味着可以读下一个块，不必等价于一条消息完成。只有最后一步能交付 10 字节。
- 三块共 24 字节。与第九章示例的 24 字节视频**正文**只是数值偶合。第 6 节会把真正的 24 字节样例再加上 RTMP 头。

### 4.4 9000 字节、4096 上限时，究竟发送多少

设 L 为正的消息正文长度，B 为出块正文上限，N 为块数，h 为基本头字节数，e 为每块扩展时间字节数。按当前 0+3 生成策略，同一 CSID 采用相同的基本头宽度。

~~~text
N = ceil(L/B) = floor((L−1)/B)+1
线上 RTMP 字节数 W = L + 11 + N×(h+e)
~~~

L=9000、B=4096、CSID=5、时间 80。N=3，正文依次是 4096、4096、808，h=1、e=0，W=9014。若仍用 128，N=71，W=9082，相差 68 字节。B 变大减少头开销，也使解析器等待一整块正文时可能需要积攒更多数据。真实延迟还取决于网络、队列和调度，不能仅凭节省 68 字节选择最佳块长。

[外层容量预估](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L421)为 L+8N+1024=10048，[CreateChunk 内部要求](../../ECloudAssistant/Pusher/rtmp/RtmpChunk.cpp#L51)为 L+8N+16=9040，函数实际返回 9014。前两者都不是发送长度。边界再手算一遍，L=4096 时 N=1，L=4097 时 N=2，不会在刚好整除时产生多余空续块。

### 4.5 独立手写四种块头，避免同一实现自证

若只把 CreateChunk 生成的字节交给 Parse，测不到 fmt=1、2。打开[实验向量](../实践/rtmp10.cpp#L93)，同一 CSID=5，块上限 128，每行都是一条完整的新消息。

~~~text
05 00 00 64 00 00 01 09 01 00 00 00  41
45 00 00 28 00 00 02 09              42 43
85 00 00 1e                          44 45
c5                                   46 47
~~~

|输入|继承和变化|恢复的时间|正文|
|---|---|---:|---|
|05|fmt 0，长 1，类型 9，MSID 1|0x64=100|A|
|45|fmt 1，改长 2，类型仍为 9，增量 0x28|100+40=140|BC|
|85|fmt 2，继承长 2，增量改成 0x1e|140+30=170|DE|
|c5|上条消息已经完成，本次为 fmt 3 新消息，复用最近增量 30|170+30=200|FG|

这里 C5 后面为何有两个字节？因为上次显式长度是 2，且上一条已经交付，index 已清零。若上一条只收了一部分，C5 后面的负载仍属于旧图，不能再加一次时间。**同一个 C5，解释依赖该 CSID 的历史。**

### 4.6 扩展时间戳和一个已复现的差异

三字节最大值 0xffffff=16777215。它用作扩展标志，所以普通字段最大的直接值是 16777214。以毫秒为单位，16777215 ms=4 小时 39 分 37.215 秒。绝对时间从零连续增长的发布器运行到这里会切换编码，使用增量头时则要看增量是否达到阈值。

- [发送侧](../../ECloudAssistant/Pusher/rtmp/RtmpChunk.cpp#L59)在时间达到阈值时写 ff ff ff，再追加四字节大端值，续块也追加。例 0x01000000=16777216，扩展字段为 01 00 00 00。9000 字节案例的三块各多 4 字节，W=9026。
- [服务侧](../../ENET/RtmpServer/RtmpChunk.cpp#L161)先确认扩展字段完整。fmt 0 看绝对值，fmt 1、2 看增量，fmt 3 根据 has_ext_ts 决定是否读取。若只到 3 个扩展字节，本次应返回 0，不能先给消息累加时间。
- **实测差异。** 另起一个干净解析器，先输入 4.5 的第一行，时间为 100，正文 A 完整结束。下一条直接输入 `c5 42`，表示同长度新消息 B。按 [RTMP 1.0 §5.3.1.2.4](https://rtmp.veriskope.com/pdf/rtmp_specification_1.0.pdf#page=15)，这种紧随类型 0 的类型 3 新消息应把前一绝对时间作为增量，故 100+100=200。两套解析器本次均得到 **100**。
- **原因。** [服务端](../../ENET/RtmpServer/RtmpChunk.cpp#L207)和[发布端](../../ECloudAssistant/Pusher/rtmp/RtmpChunk.cpp#L180)在 fmt 0 后均令 timestamp_delta=0。此例没有扩展字段，下一条 fmt 3 新消息加的是零。普通续块的 index 大于 0，不走这条新消息计算路径。项目自己的发送器每条新消息都发完整头，常规项目联调不容易触发它。
- **改进建议，未改源码。** 明确保存上一条非 3 头的时间语义，区分续块和下一条独立消息；让类型 0 后可复用的初始增量符合上述规则。修后要求本例 MATCH，同时保持 4.3 三块时间全为 80、4.5 的 100/140/170/200 不变，并单测扩展时间、零时间和重复 fmt 3。不能给每个续块无条件加上 100。

## 5. 接收状态机、缓冲区与内存

### 5.1 为什么一次 Parse 有时只消耗头

[服务端 HandleChunk](../../ENET/RtmpServer/RtmpConnection.cpp#L108)反复构造输出消息，调用 [Parse](../../ENET/RtmpServer/RtmpChunk.cpp#L18)。一次调用通常只做一个阶段。外层先看是否交付完整消息，再看消费量决定是否继续。ret<0 结束处理，ret=0 等新字节，ret>0 仅说明游标前进。

~~~mermaid
flowchart TD
    H[PARSE_HEADER] --> Q{头和扩展字段齐全}
    Q -->|否| W[保留未消费字节 等下次读]
    Q -->|是| B[更新对应 CSID 的字段并消费头]
    B --> D[PARSE_BODY]
    D --> R{本块需要的正文已齐}
    R -->|否| W
    R -->|是| I[拷入 playload 并增加 index]
    I --> F{index 等于总长}
    F -->|否| H
    F -->|是| O[交付消息并重置本 CSID 正文状态]
    O --> H
~~~

图示正长度消息。未读够正文时，已经消费的头不必重读，state_ 仍为 PARSE_BODY。把 4.3 的 24 字节按 5、9、2、8 字节送入，逐次推演。

|本次新到|进入时与余量相加|本轮实际行为|退出时|
|---|---|---|---|
|5|5|首头需要 12，返回 0|余 5，等头|
|9|14|吃 12 字节头，正文只有 2，仍要等足 4|余 2，等体，index=0|
|2|4|复制 ABCD|余 0，等下一头，index=4|
|8|8|依次消费 1、4、1、2|余 0，交付 ABCDEFGHIJ|

因此，收到一半正文时 index 不一定马上增加。它统计已复制入消息的正文，不统计还停在 BufferReader 中的字节。若 ret=0 时不退出外循环，空等同一段数据会浪费 CPU。

### 5.2 交错、共享指针和生命周期

[解析器成员](../../ENET/RtmpServer/RtmpChunk.h#L45)分两层。一个 state_ 和 chunk_stream_id_ 表示当前字节位置正处于哪个块；map 中每个 CSID 保存对应消息头、index、时间和正文缓冲。交错只能发生在完整块之间。

给 CSID 5 的 ABCD 后插入完整 CSID 6 的 Z，再继续 CSID 5 的 EFGH、IJ。5 暂存 index=4，6 先交付 Z，最后 5 交付 ABCDEFGHIJ。实验里的 Z 是模拟另一块流的测试字节，类型仍写 9，不是实际 AMF 元数据。测试只检查重组层。

[完整消息输出](../../ENET/RtmpServer/RtmpChunk.cpp#L35)先将结构复制到 out_rtmp_msg，其中 shared_ptr 共享已有负载。随后 [Clear](../../ENET/RtmpServer/RtmpMessage.h#L34)把 index 清零，保留长度、类型、流 ID 和恢复时间所需的历史，并为下一条消息分配新缓冲。若直接覆盖旧内存，异步使用者可能看到下一帧。若清掉所有头字段，下一条 fmt 2 或 3 就无法解释。

这里也有代价。以 9000 字节为例，旧包仍被持有、新缓冲已经申请时，仅这两个正文就可能占 18000 字节。另有 TCP 缓冲、分块输出和会话队列。改进可考虑按需分配和可归还的缓冲池，但要验证引用寿命、不同长度切换和慢消费者持有旧包时的内存峰值。不要仅凭 shared_ptr 就断言零复制。

### 5.3 应用队列清空能证明什么

[发布侧发送](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L428)在机器人编译分支调用 [SendAndFlush](../../ENET/EdoyunNet/TcpConnection.cpp#L118)，传入 500 ms。先加锁追加待发数据，尝试发送，剩余未写完就计算截止时间、解锁等 POLLOUT，再重新加锁检查。失败会断开连接。500 是这次调用的等待预算，不是播放延迟保证。

对比[服务侧发送](../../ENET/RtmpServer/RtmpConnection.cpp#L644)，后者把生成的缓冲交给 SendStream。发布侧 SendVideoData 返回 true 也不会把远端落盘结果带回来。即使应用队列清空，后续还有内核缓冲、网络、远端解析、解码和呈现。若一次发送占用 200 ms，相当于占用 25 fps 的 5 个名义帧周期；新图可能在上一章的 pending_ 槽内相互覆盖。这是推导，不是实测丢帧数。

## 6. 完整案例：把上一章的 24 字节送进会话

回到 /live/ros01。假设已经拿到 MSID=1 和 Publish.Start，首个关键样本的 DTS=2、时间基 1/25，则 [换算](../../ENET/RobotSim/RobotCameraPusher.cpp#L398)为 2×1000÷25=80 ms。此处用第九章的占位切片手算封装，不拿它作为可解码样片。

1. [PushVideoFrame](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L276)识别类型 5，首次通过门槛。先[发送元数据，再发 AVC 序列头](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L334)。[元数据封装](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L315)依次写 @setDataFrame、onMetaData、ECMA 数组。服务端 [HandleNotify](../../ENET/RtmpServer/RtmpConnection.cpp#L225)剥外层方法，解对象并交给 session。配置消息以 17 00 开始，时间为 0。
2. [生成样本正文](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L347)时，三段 NAL 长 2、3、2，每段带 4 字节长度，前置 5 字节视频头。5+3×4+2+3+2=24，十六进制 0x18。
3. [SendVideoData](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L329)把 type_id=9、_timestamp=80、stream_id=1、lenght=24 和 playload 放进消息。这两个拼写与源码一致。选择 CSID 5，块上限 4096，首块就能放完，发出以下 36 字节。

~~~text
05 00 00 50 00 00 18 09 01 00 00 00    RTMP 完整头
17 01 00 00 00                         关键样本，合成偏移 0
00 00 00 02 06 aa                      SEI 占位
00 00 00 03 65 bb cc                   IDR 切片占位
00 00 00 02 65 dd                      IDR 切片占位
~~~

4. 服务端首轮消费 12 字节，第二轮复制 24，index==lenght 后 [HandleMessage](../../ENET/RtmpServer/RtmpConnection.cpp#L137)按 9 分发。[HandleVideo](../../ENET/RtmpServer/RtmpConnection.cpp#L307)把 0x17 拆为高半字节 1 和低半字节 7。本例第二字节 01，保留媒体时间 80；之前的 17 00 则走[缓存配置分支](../../ENET/RtmpServer/RtmpConnection.cpp#L333)，复制序列头并将内部类型改为 RTMP_AVC_SEQUENCE_HEADER，时间置零。
5. 两者最终进入 [session->SendMediaData](../../ENET/RtmpServer/RtmpConnection.cpp#L344)。此时接收程序已得到整条消息。能否送到每个播放者、能否写到盘上，要继续跟会话和录像线程。真实可解码图像的联调证据见[第九章录像检查](09-视频采集、像素格式与H264编码.md#72-在隔离环境复现实际编码及录像)。

**现场对照。** 若信令设备名是 ros01，发布端路径却为 /factory/ros01，播放器请求 /live/ros01，两个连接甚至都可以出现成功状态，但属于不同会话。先在发布端、服务端事件与播放器输入上逐字核对路径，再查 H.264。实际部署还要区分发布端到服务端的可达地址与下发给观看端的可达地址。

## 7. 两个可以独立复现的实验

在 WSL Ubuntu 24.04 的 Bash 中进入项目根目录。使用 g++、Python 3 和 CMake。实验一只依赖 Linux 本地套接字和编译器，实验二按 [RobotSim 构建依赖](../../ENET/RobotSim/CMakeLists.txt#L5)准备 FFmpeg、OpenCV、EGL、GL、GLU 等开发包。两个实验都不调用 ROS，不发布运动指令。以下路径含中文，注意在仓库根目录运行。

### 7.1 分别编译两套协议实现

[rtmp10.cpp](../实践/rtmp10.cpp)通过 socketpair 将固定字节交给项目的 [BufferReader::Read](../../ENET/EdoyunNet/BufferReader.cpp#L78)。为什么要编两次？两套同名类分别链接，避免同名符号互相干扰。为什么不只测整包？实际网络可能在任何字节间隔处分次交付。实验对同一序列分别整段投入、每次只投入一个字节，比较结果。

~~~bash
set -eo pipefail
b=$(mktemp -d /tmp/course10.XXXXXX)
for src in ECloudAssistant/Pusher/rtmp ENET/RtmpServer; do
  echo "$src"
  g++ -std=c++17 -g -I"$src" -IENET/EdoyunNet docs/实践/rtmp10.cpp \
    "$src"/{RtmpChunk,RtmpHandshake,amf}.cpp ENET/EdoyunNet/{BufferReader,BufferWriter}.cpp \
    -o "$b/${src##*/}"
  "$b/${src##*/}"
done
~~~

两个程序分别为 `$b/rtmp` 和 `$b/RtmpServer`，本次各输出一次相同结果。

~~~text
handshake 1537/3073/1536 tail=4
AMF0 publish bytes=28
fmt 0/1/2/3 ms=100,140,170,200 split+joined PASS
interleave 6,5 wire=9014 extended=12 PASS
fmt0 then NEW fmt3 observed=100 spec=200 DIFF
~~~

|练习|检查方式|边界|
|---|---|---|
|[握手](../实践/rtmp10.cpp#L36)|先缺 1 字节，再补齐，比较 S2 和 C1、C2 和 S1，检查尾部 next|每个程序内部使用同一套实现模拟双角色，下一实验才是两端互联|
|[AMF0](../实践/rtmp10.cpp#L52)|与手写 28 字节逐字节比较，再解方法名和流名|仅覆盖该命令，不能代表完整 AMF0 类型兼容|
|[拆组](../实践/rtmp10.cpp#L93)|既有独立构造的四种头，也有真实 CreateChunk 编出的 4 字节分块与 9000 字节样例|短样例核对所有字节，长样例检查总长度与完成条数|
|[扩展字段](../实践/rtmp10.cpp#L113)|CSID 5、64、319、320 和时间 0xfffffe、0xffffff、0x1000000 共 4×3=12 组|每组验证重组后的 CSID、时间和内容，属于本实现往返测试|
|[规范差异](../实践/rtmp10.cpp#L121)|独立输入 fmt 0 后立即用 fmt 3 发另一条消息|DIFF 单列观察，当前实验退出 0 也不代表规范全通过|

若把最后一项纳入严格回归，可在 Bash 中单独执行以下判断。当前输出包含 DIFF，grep 找不到 MATCH 时会返回非零。完成修复后应同时核对两端为 MATCH。不要把当前错误值 100 固化成预期正确值。

~~~bash
for exe in "$b/rtmp" "$b/RtmpServer"; do
  "$exe" | grep 'spec=200 MATCH'
done
~~~

上述命令若与 set -e 同用，会在首次不匹配时退出当前脚本。要独立跑下一实验可另开 Bash。两段构建都使用临时目录，第二段会给 b 重新赋值。

### 7.2 本机真实发布协商与同名重发

[publish10.cpp](../实践/publish10.cpp)链接构建产物 RobotRtmp 和 EdoyunNet。服务端独立进程监听回环临时端口。A 等到发布成功才让 B 申请同一路径，B 断开时检查 A 仍在发布，关闭 A 后等待 300 ms 再让 C 申请。等待值仅用于本次测试调度，不能当作会话释放时限。这一实验不需要真实相机，也不送伪造的 H.264 帧。

~~~bash
set -eo pipefail
b=$(mktemp -d /tmp/pub10.XXXXXX)
cmake -S ENET -B "$b" -DBUILD_TESTING=OFF -DBUILD_ROS_ROBOT=OFF
cmake --build "$b" --target RobotRtmp RtmpSvr -j4
g++ -std=c++17 -g -DENET_PUBLISHER -IECloudAssistant/Pusher/rtmp -IENET/EdoyunNet \
  docs/实践/publish10.cpp -L"$b/lib" -lRobotRtmp -lEdoyunNet -pthread -o "$b/pub"
(
  port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')
  log="$b/server.log"
  "$b/bin/RtmpSvr" 127.0.0.1 "$port" >"$log" 2>&1 &
  pid=$!
  trap 'kill "$pid" 2>/dev/null || true; wait "$pid" || true' EXIT
  for i in {1..100}; do
    if grep -q 'rtmp server listening' "$log"; then break; fi
    sleep .05
  done
  grep 'rtmp server listening' "$log"
  "$b/pub" "$port"
  sleep .3
  cat "$log"
  grep -q 'HasPublisher /live/lesson10' "$log"
  test "$(grep -c 'publish.start, stream_path=/live/lesson10' "$log")" = 2
  test "$(grep -c 'publish.stop, stream_path=/live/lesson10' "$log")" = 2
)
~~~

子 shell 的 EXIT 处理只停止它启动的测试服务，日志保留在 `$b/server.log`。临时端口探测与绑定之间可能被占用，若监听失败先查看日志再重建。两次创建的是不同临时目录，避免复用旧构建的绝对路径。

**实测节选。** 下方分开列出客户端和服务端关键行，重复的握手日志已略去。命令收尾检查了两次 start、两次 stop 和同名占用日志。

~~~text
[RTMP] START_CONNECT
[RTMP] CretaeStream
[RTMP] START_CREATE_STREAM
[RTMP] publish
[RTMP] NetStream.Publish.Start
A publishing, B disconnected
C republish PASS

[Event] session.create, stream_path=/live/lesson10
[Event] publish.start, stream_path=/live/lesson10
HasPublisher /live/lesson10
[Event] publish.stop, stream_path=/live/lesson10
[Event] session.destroy, stream_path=/live/lesson10
[Event] session.create, stream_path=/live/lesson10
[Event] publish.start, stream_path=/live/lesson10
[Event] publish.stop, stream_path=/live/lesson10
[Event] session.destroy, stream_path=/live/lesson10
~~~

实验证明当前两套实现在本机能完成命令交互、顺序拒绝同名发布，释放后可再次发布。日志没有直接打印 B 收到的错误对象，BadName 来自服务端源码分支，实验只断言 B 已断开和服务端命中 HasPublisher。没有验证并发抢占、跨网段、播放端首图或生产性能。第九章曾用实际编码器和服务录像完成媒体联调，两次实验的范围不同。

### 7.3 如何跟断点

先用实验一的 `-g` 产物。若有 GDB，执行 `gdb "$b/RtmpServer"`，这里指实验一第二个离线程序，服务进程的实际名称是 RtmpSvr。实验二要调库内代码可在 CMake 配置时加 `-DCMAKE_BUILD_TYPE=Debug`。联调暂停过久会触发超时，建议先调离线向量。

|断点|看什么|正确的观察顺序|
|---|---|---|
|[握手入口](../../ENET/RtmpServer/RtmpHandshake.cpp#L14)|handshake_state_、buf_size、pos|缺 1 字节时不消费，最后 C2 后余 4|
|[方法分发](../../ENET/RtmpServer/RtmpConnection.cpp#L178)|method、bytes_used、rtmp_msg.stream_id、stream_name_|先读方法，分支内解参数后再看流名|
|[解析块头](../../ENET/RtmpServer/RtmpChunk.cpp#L147)|fmt、csid、header_len、bytes_used|先读基本头，再确定还缺几字节|
|[更新时间](../../ENET/RtmpServer/RtmpChunk.cpp#L204)|rtmp_msg.index、_timestamp、timestamp_delta、has_ext_ts|注意是续块还是独立新消息，观察 100 与 200 的分叉|
|[拷贝正文](../../ENET/RtmpServer/RtmpChunk.cpp#L269)|chunk_size、index、lenght|短消息依次复制 4、4、2|
|[发布回执](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L289)|state_、status、is_publishing_|执行赋值后才为 true|
|[服务端视频](../../ENET/RtmpServer/RtmpConnection.cpp#L333)|frame_type、code_id、playload[1]、ts|用第九章媒体实验才能命中，纯协商测试不会进这里|

调试器中可用 `x/12bx buf` 看满 12 字节的完整头，先确认可读长度。日志用 `grep -nE 'HandleConnect|HasPublisher|session[.]|publish[.]' "$b/server.log"`。排查时把同一路径、同一个连接的事件排到一条时间线上；本次客户端打印与服务端文件分开，不能只按终端输出先后推断网络时序。

### 断点练习：发布返回成功，为什么观看端仍可能没有图？

把日志里的“发出”拆成几个可以逐一核对的动作。

1. [PushVideoFrame 末尾](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L369)调用 SendVideoData 后返回 0，没有用它的布尔结果决定这里的返回值。先检查是否到达这个分支，不能把所有返回路径混在一起。
2. 在 [SendVideoData](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L329) 看连接状态、时间戳和长度，再进入 [SendRtmpChunks](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L419)。后者返回 void，调用底层 Send 也没有把逐帧交付结果传回发布者。
3. 在本机隔离实验里只启动发布者和服务器，暂不接观看者。比较发布返回、服务端接收与观看数。随后加入观看者，核对参数集、首个可解关键帧与首次绘制。建议日志带流路径、发布代次和帧号，避免把旧连接的成功误配给新连接。

另一个独立问题是时间戳。本次将[同一组字节](../实践/rtmp10.cpp#L121)分别链接到发布端和服务端的 Chunk 实现，两份都得到 `observed=100 spec=200 DIFF`。前一条 fmt0 已结束，后一条 fmt3 开始**新消息**时，按用例期望 100 + 100 = 200。若它只是前一消息的续块则仍为 100。回归应保留两种输入，即使双方结果一致、进程正常退出也要检查 DIFF。

## 8. 现场排查与回归设计

### 8.1 信令回了地址，机器人只打印 publish

- **现象与复现。** 在实验二观察 B。它能完成 connect 和建流，打印 publish，却拿不到可用的发布状态。真实现场还可能是服务不可达、握手不完整或响应过慢。
- **定位。** 先找 [OpenUrl](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L195) 返回值，再看 Connect、START_CONNECT、START_CREATE_STREAM、publish 和 [NetStream.Publish.Start](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L289)。若连 Connect 都没有，回查握手和 TCP。若有 publish，查服务端 [HasPublisher](../../ENET/RtmpServer/RtmpConnection.cpp#L417) 和路径。无证据时不能把所有超时都归为重复发布。
- **处理与原理。** 确认新旧进程的设备身份及预期发布者，避免双进程使用同一路径。按正常关闭流程释放旧发布者，再由正确实例发布。单纯延长等待无法消除路径冲突。
- **验证与预防。** 验证旧路径 stop、新路径 start、序列头及首个 IDR 依次可见。保留同名、不同名、重启重发三组回归。建议日志补连接编号、阶段、状态码和耗时。实验二只实测了顺序同名和关闭重发。

### 8.2 小控制消息正常，视频一大就解析错位

- **复现。** 在纸上把 4.3 的发送上限设为 4，接收端仍按 128 计算。前者在 ABCD 后写 c5，后者认为还要连续取 10 个正文字节，于是会把续块头也计入正文。小于等于 4 的消息恰好看不出差别。
- **定位。** 观察 [SetInChunkSize](../../ENET/RtmpServer/RtmpConnection.cpp#L154)何时生效，核对是否误用了反方向的 60000，再核对 [本块长度](../../ENET/RtmpServer/RtmpChunk.cpp#L253)、接收游标和 0xc5 的偏移。若 offset 合理但正文不符，再看上游是否把 NAL 长度误当消息总长。
- **修复与原理。** 分方向维护协商值，保留握手后和控制消息后尚未消费的字节，按当前 CSID 的剩余长度取正文。改变 TCP read 缓冲大小不会修复协议边界。
- **验证与预防。** 增补长度 B−1、B、B+1、2B 的固定样本，逐字节和整段投入都核对正文；保留跨 CSID 交错回归。当前实验已覆盖短消息交错、9000 字节分块和两种输入粒度。

### 8.3 视频起播正常，换发布器后时间戳偶尔重复

- **复现与归因。** 用 4.6 和 7.1 的独立新消息样本，已经复现 100→100。若异常只发生在长时间运行后，另查扩展时间戳。不能用本次短样本推定某次现场冻结一定由它造成。
- **定位。** 同时记录 fmt、csid、进入时 index、最近时间、增量与扩展标记。区分同一消息的续块和新消息，比较原始输入与 [时间恢复分支](../../ENET/RtmpServer/RtmpChunk.cpp#L204)。如果编码 DTS 已重复，应回第九章查源头。
- **修复与验证。** 按 4.6 的建议分别维护新消息和续块语义，严格回归期望 100→200。用连续多个 fmt 3 和阈值前后的序列检查无额外跳变，并对两份协议代码都跑测试。
- **预防。** 将独立构造的合法向量和发送器往返样本一起保留。只拿自家生成的 fmt 0 首块做回放，不足以检验外部发送器的头压缩策略。

### 8.4 服务端有 publish.start，观看端仍然黑屏

- **复现。** 实验二特意只协商、不发图，能看到 start 而没有媒体。第二种练习是比较不同 app 下同名流的路径。两类现象先在纸面或隔离环境复盘。
- **定位。** 查发布者和观看者的 stream_path_ 是否一致，接着确认 [HandleNotify](../../ENET/RtmpServer/RtmpConnection.cpp#L225)、[配置缓存](../../ENET/RtmpServer/RtmpConnection.cpp#L339)、[普通视频转交](../../ENET/RtmpServer/RtmpConnection.cpp#L344)是否命中。如果连视频包都没有，查 [首个 IDR 门槛](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L300)和取图。若服务录像能解码，再转向会话与播放端。
- **处理与原理。** 路径错则修正路由；无图则修复采集；缺配置或 IDR 则核对 extradata 和切片。只有在媒体到达且可解码时，建立的发布关系才能转为用户可见画面。
- **验证与预防。** 分别记录首个发布确认、首个序列头、首个 IDR、首张解码图和实际呈现。加入冷启动、晚加入、旧发布者离开后重新发布的验证。仅第九章覆盖了服务录像解码，现场呈现仍待实测。

### 8.5 网络变慢后发送超时，控制台看到画面停顿

- **复现设计。** 在隔离测试中用可控的写入替身模拟短写、暂不可写、恢复和超时。分别让剩余缓冲在预算内和预算外清空。未在真实网络注入延迟。
- **定位。** 在 [SendAndFlush](../../ENET/EdoyunNet/TcpConnection.cpp#L118)看队列是否为空、remaining、poll 返回值、连接关闭标志，并与 [推流检查](../../ENET/RobotSim/RobotCameraPusher.cpp#L398)和相机槽覆盖对齐。区分生成慢、磁盘慢、应用写队列阻塞与接收端显示慢。
- **处理与原理。** 根据测量结果选择降码率、限制积压或异常断开重建。任意删除已排队的部分 RTMP 字节会破坏后续边界；如需降载，应在完整媒体样本层决定并考虑参考链。
- **验证与预防。** 验证短写恢复没有重复字节，超时后连接清理，重发从配置和可解码起点开始。持续记录待写字节、发送耗时分布和首图恢复时长。不能拿 500 ms 的代码常量代替实测结果。

## 9. 简历对照与面试准备

### 9.1 每一句可以拿什么证明

[Resume.pdf](../../Resume.pdf)中“流媒体协议栈”一项可按下表回答。代码证明仓库能力，个人职责和交付范围要以自己的实际经历为准。

|简历要点|实现与难点|建议回答和追问证据|
|---|---|---|
|RTMP 收发、握手交互|[发布连接](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L41)与[服务连接](../../ENET/RtmpServer/RtmpConnection.cpp#L73)都处理分次读取和剩余字节|讲出三个长度和返回值语义。实验一验证回显与余量，实验二验证真实两端协商，播放端另用 FFmpeg|
|消息封装与还原|[CreateChunk](../../ECloudAssistant/Pusher/rtmp/RtmpChunk.cpp#L46)、[Parse](../../ENET/RtmpServer/RtmpChunk.cpp#L18)、[Clear](../../ENET/RtmpServer/RtmpMessage.h#L34)|说明按 CSID 保存上下文与缓冲寿命。手算 9000→9014，解释 6 比 5 先完成的交错案例|
|四种块头与增量压缩|[恢复时间](../../ENET/RtmpServer/RtmpChunk.cpp#L204)与[生成头部](../../ECloudAssistant/Pusher/rtmp/RtmpChunk.cpp#L57)|建议说“接收侧解析四种块头，发送侧完整首头加压缩续头”。未实现发送端跨消息自动选 1、2，存在已复现的 0→3 特例|
|AMF0 编解码|[发布命令](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L209)、[服务端解码](../../ENET/RtmpServer/amf.cpp#L6)|能写出 28 字节并解释事务号和流 ID。当前处理所用的协议子集，枚举存在不等于所有类型都完整支持|
|建流后发序列头、元数据和媒体|[发布确认](../../ECloudAssistant/Pusher/rtmp/RtmpConnection.cpp#L289)、[首帧逻辑](../../ECloudAssistant/Pusher/rtmp/RtmpPublisher.cpp#L300)|精确顺序是首次满足 IDR 条件时先元数据、再已有 AVC 序列头、再图像。若简历文字暗示序列头先于元数据，口述按源码修正|

### 9.2 一分钟口述

> 机器人收到建流请求后，先把地址拆成应用和流名。TCP 建立后，发布端与服务端通过简单握手切换到 RTMP 块解析，分别通告发送块大小。发布端用 AMF0 发送 connect、createStream 和 publish，直到收到 Publish.Start 才允许推送。编码器给出首个 IDR 后，发布器先送元数据和 AVC 配置，再把视频正文按块发送。服务端按 CSID 保存头字段与未完成的正文，重组后按流路径交给会话。本机实验验证了半包、交错和重复发布，也发现一种压缩头时间戳差异。当前发送端使用完整首头和压缩续头，接收端的兼容性需要用独立向量验证。

### 9.3 深入追问

**为什么不直接让 FFmpeg 推 RTMP？** 现有实现能把发布确认、元数据与首帧顺序、写队列行为和服务端会话事件放到项目代码中观察。代价是维护两套协议实现和互操作测试。若重选，要按外部设备兼容性、可观测性、维护成本和性能对比成熟方案，不能凭自研就断定更快。

**收到 _result 为什么还不能开始送帧？** connect 的 _result 只说明应用连接，createStream 的结果给出消息流 ID。目标路径仍可能被占用。实验二的 B 走到了 publish，却没有取得发布资格。

**如果每个新消息都用 fmt 0，为什么还需要解析 fmt 1 和 2？** 本端生成策略不能约束对方实现。一个外部发送器可以在同一块流复用 MSID、长度或增量。独立向量测的是接收能力。

**发块时 4096 比 128 大 32 倍，吞吐也提高 32 倍吗？** 不成立。9000 字节案例只少了 68 个 RTMP 头字节。用户态复制、系统调用、带宽、排队和接收等待都影响吞吐，需要固定素材和网络条件测量。

**两个发布者同时申请，实验已经证明绝不会冲突吗？** 没有。顺序拒绝与并发互斥要分别证明。若要增强，可把会话内检查和登记收成一次带锁的尝试占用，失败不发送成功状态，关闭时核对发布者身份；用同步起跑的双连接验证同一时刻只有一个有效发布者。此处是建议。

**服务端看到 publish.stop 就能释放所有录像和播放器吗？** 发布者连接退出和会话寿命不同。其他连接可以继续持有会话，录像收尾也有自己的执行路径。应分别跟踪 RemoveSink、最后一个强引用和录像状态。

### 9.4 自测与下一步

- [ ] 不看代码画出 C0 到 Publish.Start 的双向时序，说明哪个阶段可以得到 MSID。
- [ ] 手写 AMF0 publish 的 28 字节，解释连接事务号为什么不能当流 ID。
- [ ] 看到 05、45、85、c5 能还原 fmt 和 CSID，并写出四种普通消息头长度。
- [ ] 给出 5、9、2、8 的 TCP 到达序列，算出每次余量、index 和完整消息数。
- [ ] 解释 0xffffff、四字节扩展时间、fmt 3 续块与新消息的区别，复现 DIFF。
- [ ] 用日志证明旧发布者在、同名申请被拒、关闭后重发成功，再说出实验未验证的范围。
- [ ] 用 17 00 和 17 01 区分视频配置和关键样本，说明为何服务端已接收仍不能证明屏幕已显示。

下一章沿 [RtmpSession::SendMediaData](../../ENET/RtmpServer/RtmpSession.cpp#L277)继续追踪。同一路视频同时交给多个观看者和录像线程时，谁持有旧帧，谁可以慢，谁必须及时退出？

[上一章 · 视频采集、像素格式与 H.264 编码](09-视频采集、像素格式与H264编码.md) · [课程目录](../项目学习指南.md) · [下一章 · 一对多分发、慢消费者与内存管理](11-一对多分发、慢消费者与内存管理.md)
