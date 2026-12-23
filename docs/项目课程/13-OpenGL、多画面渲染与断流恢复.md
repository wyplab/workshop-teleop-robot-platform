# 13 · OpenGL、多画面渲染与断流恢复

[上一章 · 解封装、音视频线程与低延迟播放](12-解封装、音视频线程与低延迟播放.md) · [课程目录](../项目学习指南.md) · [下一章 · 三处录像与关键帧定位](14-三处录像与关键帧定位.md)

配电柜巡检时，操作员双击放大 2 号车的画面。几秒后恢复四分屏，1 号车的画面还停在上一排柜门。有人说网络掉了，有人说显卡太慢。**怎样证明最后一张新图走到了哪一步？**

这章用三种证据回答。先算出一个像素应该是什么颜色，再从项目的 OpenGL 帧缓冲里读出它，最后让本机 RTMP 源从红画面断开，再用蓝画面重新发布。颜色变了，才能排除“重绘的还是上次那张图”。现场问题是教学情境，实测范围见第 7 节。

## 1. 先把一条视频分成四个观察点

第十二章解决播放线程选哪一帧。接下来每个窗口都要把 CPU 内存里的图送给自己的 OpenGL 上下文，按照窗口大小显示，再向播放器报告进展。缺少这一步，即使解码队列一直在动，操作员也可能一直盯着旧画面。

~~~mermaid
flowchart LR
  A[每路解码队列] --> B[videoPlay 选帧]
  B --> C[pendingFrame_ 单槽]
  C -->|排队通知| D[GUI 取帧]
  D --> E[Repaint 上传三平面]
  E -->|update| F[paintGL 绘到帧缓冲]
  F -->|videoDrawn| G[本路 PlaybackHealth]
  F --> H[Qt 合成和系统显示]
  I[HUD 定时器] --> G
  G --> J[直连媒体重试]
  G --> K[遥操作检查视频丢失]
~~~

|观察点|在什么地方停下来看|能证明什么|还缺什么证据|
|---|---|---|---|
|取帧|[videoPlay](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L704) 的 `last_video_frame_ms_`|直播播放线程取到了帧|这一帧可能随后被丢掉|
|交接|[写槽](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L851) 与 [GUI 换出](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L72)|帧已交给 GUI 或被下一帧替换|控件可能无有效上下文|
|绘制|[paintGL](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L290) 的 `pendingDraw_` 和错误码|有待画数据，调用绘制后本次检查没取到 GL 错误|颜色、内容新鲜度、显示器扫描都还不确定|
|像素|[项目检查入口](../../ECloudAssistant/main.cpp#L114) 的 `grabFramebuffer`|能检查指定位置的实际渲染结果|只测中心点会漏掉黑边、倒置、局部错行|

### 1.1 跟一帧走完线程交接

1. 视频线程拿着 [AVFramePtr](../../ECloudAssistant/Codec/AV_Common.h#L16)。[写槽逻辑](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L851) 在锁内判断槽之前是否为空。空槽变成非空才需要排队通知。假设 A、B、C 连续写入而 GUI 尚未取走，槽最后指向 C，直播覆盖计数增加两次。这样 GUI 不必按顺序补播 A、B。
2. [Init 中的排队槽](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L72) 用 `swap` 把共享指针换到局部变量，释放锁之后检查帧、`stop_` 和 `isValid()`。上传期间生产者可以继续写槽。旧帧在最后一个共享引用释放后才允许回收。
3. [Repaint](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L77) 拒绝空帧和零宽高，移除加载提示，执行 `makeCurrent → repaintTexYUV420P → pendingDraw_=true → doneCurrent → update`。GUI 线程可以管理多个窗口，线程身份无法告诉驱动这次要改哪一套纹理。这里要主动选中当前控件的上下文。
4. `update()` 请求后续重绘。若连续两次上传在同一次绘制前结束，纹理已是第二张，布尔标记仍只有一个。反过来，拖动窗口引发的重复绘制也不会凭空增加新帧计数。这与第 1 步发生在不同位置，不能把两种合并都归到 `live_dropped_frames_`。

[Qt 对 QOpenGLWidget 的说明](https://doc.qt.io/qt-6/qopenglwidget.html)解释了上下文、内部帧缓冲与合成的分工。`paintGL` 由 Qt 准备绘制环境，普通槽里的 GL 操作要自己处理上下文。读回会干扰流水线，适合验收，不能拿持续读回的耗时估计正常播放性能。

## 2. 把一张有行尾填充的图交给 GPU

### 2.1 先分清图像宽度和内存行距

想象每一行货架有 352 个格子，其中只有前 322 个摆商品。如果按 322 格跳到下一排，下一排开头读到的就是上一排的空格。FFmpeg 的 `width` 表示有效宽度，`linesize[i]` 表示第 i 个平面相邻行起点的字节差。

[H264_Decoder 设置目标格式](../../ECloudAssistant/Codec/H264_Decoder.cpp#L57)，[转换输出](../../ECloudAssistant/Codec/H264_Decoder.cpp#L147) 约定为 8 位 YUV420P。一个 2×2 像素块包含 4 个亮度 Y 样本，另有一个 U 和一个 V 描述色度。以下假设宽 W、高 H 都是偶数，正行距。三个平面可以分别寻址。

|平面|本章样本有效尺寸|实际每行字节|有效字节|按整行跨度估算的字节|
|---|---:|---:|---:|---:|
|Y|322×180|352|57,960|63,360|
|U|161×90|192|14,490|17,280|
|V|161×90|192|14,490|17,280|
|合计|||86,940|97,920|

对左上角起算的像素 (x,y)=(100,60)，Y 的字节偏移为 `60×352+100=21,220`。对应色度块坐标为 `(⌊100/2⌋,⌊60/2⌋)=(50,30)`，U、V 各从自己的基址偏移 `30×192+50=5,810`。这是 CPU 的分块寻址。GPU 线性过滤时，边界处还会混合邻近样本。

### 2.2 初始化一次，每张图更新三次

- [成员定义](../../ECloudAssistant/Puller/Render/OpenGLRender.h#L39) 将纹理和程序保留在控件内。[尺寸检查](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L306) 发现宽高变化先释放旧纹理。`initTexYUV420P` 每帧都会进入，只有指针为空才分配。
- [Y 的分配](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L333) 使用 Target2D、R8_UNorm、Linear，保存源尺寸并重算视口。[U 和 V](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L355) 的宽高各除以 2。R8 每个纹素只存一个归一化通道，所以稍后着色器都读 `.r`。线性过滤让缩放和色度放大更平滑，也避免依赖额外的缩小层级。
- [逐平面上传](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L321) 给每张纹理分别传 `Red + UInt8 + data[i]`，切换 `rowLength`。GL 的行长以像素计，当前一个平面像素恰好一个字节，才可以直接用字节行距。换成 RGB24 必须重新计算像素行长和对齐。NV12 的 UV 交错存放，也不能把同样三次调用照搬过去。

**读注释时做一次交叉检查。** 代码确实给 Y 设 H、给 U/V 设 H/2 的 `imageHeight`。普通二维上传的有效行数由纹理上传区域决定，`UNPACK_IMAGE_HEIGHT` 用于多层数据的图像间距。仅凭这段历史注释无法认定过去发生过整帧越界。排错先看分配尺寸、指针、行距和解包对齐。参阅 [Khronos 像素存储规则](https://registry.khronos.org/OpenGL-Refpages/gl4/html/glPixelStore.xhtml) 和 [Qt 传输参数](https://doc.qt.io/qt-6/qopenglpixeltransferoptions.html)。

本次行距都能被 4 整除。若外部输入紧排且行距为 161，按 4 字节对齐会跨到 164。建议在确认布局后显式匹配 alignment，必要时先复制到规范缓冲区。当前 U/V 尺寸直接向下取整，奇数宽高、负行距、缺平面都需要在接入处另验，不能用本次 PASS 推断已支持。

### 2.3 为什么不先转成 RGB 再交给 Qt

偶数尺寸每帧有效载荷 `B=W×H+2×(W/2)×(H/2)=1.5WH` 字节。设 N 路、每路每秒实际上传 f 帧，理论有效上传量 `NfB`。四路 1920×1080、每路 25 次上传，得到 `4×25×3,110,400=311,040,000` 字节/秒，约 311 MB/s。RGB24 同条件约 622 MB/s。CPU 转 RGB 便于复用普通图像接口，但增加转换与上传负担。当前仍有 CPU 格式转换和三次 setData，不能宣称零拷贝。上式未包含填充、驱动内部复制、解码队列、窗口合成和 GPU 等待，也与 RTMP 压缩码率不同。

## 3. 四个顶点怎样变成彩色画面

### 3.1 先搭好一块矩形屏幕

[main](../../ECloudAssistant/main.cpp#L73) 在创建应用和控件前请求 OpenGL 3.3 Core。[initializeGL](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L140) 初始化函数表，加载两份 Qt 资源并编译、链接。若黑屏，先看此处的版本和编译日志。程序对象非空也可能链接失败。

[顶点数组](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L10) 每个顶点连续保存 `x,y,z,u,v`。前三个数描述顶点位置，后两个数在纹理中定位。4 个顶点共 20 个 float，单精度每个 4 字节时合计 80 字节。

|对象|装什么|在哪里用|
|---|---|---|
|VBO|四个顶点的数据|[生成和上传](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L178)|
|VAO|顶点属性怎样读以及索引缓冲绑定|[位置属性](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L199) 和 [纹理坐标](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L209) 的步长均为 20 字节，第二项偏移 12 字节|
|EBO|[六个索引](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L18) 分成 (0,1,3) 和 (1,2,3)|[glDrawElements](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L285) 取出两个共享边的三角形|

沿着一个角检查方向。数组里的右上顶点 `(1,1,0,1,1)` 经过[顶点着色器](../../ECloudAssistant/UI/brown/vertex.vsh#L7) 变成 `(1,-1,0,1)`，纹理坐标仍是 (1,1)。原来右下的点翻到右上，对应 (1,0)。这样输入第 0 行出现在上方。若 CPU 也做上下翻转，会再次颠倒。三角形内部的采样坐标由光栅化插值得到。

### 3.2 算一个能从显存读回验证的颜色

[设置采样器](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L168) 把 tex_y、tex_u、tex_v 对应到纹理单元 0、1、2。[绘制前](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L274) 按同样顺序绑定纹理。写给采样器的整数是单元编号，纹理对象要另行绑定。

看[片元着色器](../../ECloudAssistant/UI/brown/fragment.fsh#L13)。记三个原始字节为 Y、U、V。先转成 `y=Y/255`、`u=U/255−0.5`、`v=V/255−0.5`。按 GLSL 矩阵构造的列顺序展开 [mat3 与乘法](../../ECloudAssistant/UI/brown/fragment.fsh#L19)，得到归一化的红、绿、蓝分量。

~~~text
r = y              + 1.13983 v
g = y − 0.39465 u − 0.58060 v
b = y + 2.03211 u
~~~

用[样本生成器](../实践/render13.cpp#L30) 的上半幅演算。这里取色块内部，避免在交界处混色。

1. (Y,U,V)=(128,64,192)，于是 `y≈0.50196`、`u≈−0.24902`、`v≈0.25294`。
2. 为了直接得到 8 位读数，把等式乘以 255。红色约为 `128+1.13983×64.5=201.52`，绿色约为 `128+0.39465×63.5−0.58060×64.5=115.61`，蓝色约为 `128−2.03211×63.5=−1.04`。
3. 在本次普通 8 位输出上，超范围分量截到 0 或 255，再取整，期望 **(202,116,0)**。下半幅使用 (127,191,63)，同理得到 **(53,139,255)**。上下两点同时匹配，可以检测上下倒置和常见的 U/V 绑定错误。

着色器注释写了 BT.601，运行行为以上面这组固定系数为准。这里没有按帧读取矩阵和量程。例如近中性色 Y=16 时，当前亮度约 0.063，若输入按视频有限范围编码，黑电平的亮度预期是 `(16−16)/(235−16)=0`。现场灰黑、偏色先查上游有没有已经转换量程，再考虑把色彩参数传给 shader。不能在两处重复扩展。

### 3.3 画面比例与高分屏

[resizeGL](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L221) 在源尺寸未知时直接返回。第一次创建 Y 纹理会[主动重算布局](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L350)。设控件逻辑宽高 w、h，源图宽高 W、H，等比例完整显示的缩放倍数是 `s=min(w/W,h/H)`。显示尺寸为 `(Ws,Hs)`，居中偏移为 `((w−Ws)/2,(h−Hs)/2)`。用较小比例能保留边缘仪表，代价是留黑边。

例如源 1280×720，控件 640×480。比例取 0.5，画面 640×360，上下各留 60。设备像素比 d=1.75 时，[视口](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L268) 传入 `(0,105,1120,630)`。若沿用逻辑坐标，就只占实际 1120×840 帧缓冲的一部分。`QSizeF`、`QPointF` 保留小数，传给 GL 时再转整数。`m_rect` 另存整数矩形，排查边缘点击偏差时可对照 [GetPosRation](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L104)。

[paintGL](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L254) 先清背景，再检查程序和三张纹理。完成绘制后，只有 pendingDraw_ 为真才消费它并检查错误。即便报错，这次标记也已清掉。错误可能来自更早的 GL 操作，定位时在调试构建中分段检查初始化、上传和绘制。

### 3.4 停播与销毁

[StopMedia](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L96) 置停止标记、改变健康状态、等待播放线程结束、清空待画槽并清屏。[clearVideo](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L66) 清待绘标记，在有效上下文中[销毁三张纹理](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L377)，下次重绘只剩背景。后续同尺寸开流仍能按空指针新建纹理。[析构](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L40) 还负责缓冲区、VAO 与程序。切流可以复用控件，关窗才走完整销毁。若一格重连时全部窗口顿一下，先量 GUI 线程在 join 和媒体关闭中花了多久。

## 4. 四个窗口，各自有什么，共享什么

[命令行入口](../../ECloudAssistant/main.cpp#L358) 收集最多四个源。[OpenRobots](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L123) 还可以把设备编码拼成 `sig://主机:端口/设备?self=前缀_序号`。下面按 [OpenSources](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L151) 追踪 A、B、C 三路。

1. 空列表直接失败，保留原布局。非空则先 [CloseAllTiles](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L93)，逐个 Disconnect 并删除播放器、按钮和外框，重置活动与放大索引。换源失败没有自动回滚旧画面。
2. 三路采用两列。下标 i 从 0 开始，行号为整数除法 `i/2`，列号为 `i%2`，因此 A 在左上、B 在右上、C 在左下。第五路不会被创建。
3. [每格 new AVPlayer](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L185)，外框持有播放器，播放器下挂角标。各自有媒体上下文、播放线程、待画槽、纹理、健康状态和计时器。外层传入同一个 loop_，窗口事件和 GL 槽也共用 GUI 线程。独立状态能隔离故障记录，无法隔离 GUI 阻塞。
4. [分流入口](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L198) 遇到 sig 地址走 Connect，否则走 OpenUrl。`anyOk` 只要求至少一个入口返回真。异步打开还可能失败，默认依然 [选第 0 格](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L252)。不能拿窗口数量作为成功播放路数。
5. [信号绑定](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L227) 把按钮和单击连到 SetActiveTile，双击连到 ToggleMaximizeTile，HUD 快照排队更新本格标签。[换设备](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L262) 在只剩一个编码且有对应接收者时可发出切回单画面的信号。

### 4.1 绿色边框到底说明什么

|操作|本地变化|还要另查的状态|
|---|---|---|
|单击 B|[SetActiveTile](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L302) 令 activeIndex_=1，B 获取焦点，已有控制器按活动格启用手柄，其他格清按键|[手柄门控](../../ECloudAssistant/Teleop/TeleopController.cpp#L213) 和 [清键](../../ECloudAssistant/Teleop/TeleopController.cpp#L63) 都是本地输入处理，控制权要看信令与遥测|
|看见 ACTIVE 和 OBS 同时出现|[角标](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L401) 分别计算本地选中与设备状态|收到遥测且 is_controller 为假时会显示 OBS。选中观察者完全可能|
|双击 B|[放大](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L332) 隐藏 A、C 的外框并激活 B，再双击恢复|没有调用 StopMedia，也没有在这里暂停其他格的超时检查|

**容易漏掉的交叉影响。** 隐藏窗口可能仍有解码和纹理上传，却迟迟没有 paintGL。定时器如果继续运行，健康检查可能把不可见误判为绘制停滞。第 7 节验证了隐藏后待绘标记仍在，尚未实测完整多画面触发重试或急停。建议分别记录可见性、最后取帧和最后新绘制时间。对遥操作，应把“操作者是否具备有效视图”单独纳入控制策略，不能为了消除告警就屏蔽保护。

## 5. 断流之后，哪一层负责恢复

### 5.1 先找谁启动了这条流

[OpenUrl](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L284) 按前缀把 rtmp、rtsp、http、https 归为直播。先重置健康状态，只在直播且没有 sig_conn_ 时保存 retryUrl_。因此 HTTP 上的有限长度录像也可能在播完后重连。磁盘文件走另一分支，暂停几秒不应引发直播重试。

[HandleStartStream](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L1104) 停旧媒体，重建播放所需对象，[复位 stop_ 等标志](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L1127)，在启动异步解封装前标记直播属性。Open 当场失败可立即返回 false。启动成功只表示任务已经发出，直播在此时 [begin](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L1151)，再启动音视频线程。异步[打开失败](../../ECloudAssistant/Codec/AVDEMuxer.cpp#L703) 或[读流结束](../../ECloudAssistant/Codec/AVDEMuxer.cpp#L812) 也能置 live_stream_ended。排查时要区分同步返回值与工作线程结果。

### 5.2 用纸笔跑 PlaybackHealth

[PlaybackHealth](../../ECloudAssistant/Puller/UI/PlaybackHealth.h#L7) 是每格独立的状态机。它接收外部送入的毫秒数，因此测试可直接喂 4999 和 5000，无须真实等待。实际由 GUI 槽和 [200 ms 的 HUD 定时器](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L90) 驱动。

~~~mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Waiting: 直播 begin
    Waiting --> Playing: 新绘制 drawn
    Playing --> Playing: 后续新绘制
    Waiting --> Failed: 已结束或等满 5000 ms
    Playing --> Failed: 已结束或停画满 2000 ms
    Failed --> Idle: 直连 StopMedia
    Idle --> Backoff: cooldown
    Backoff --> Waiting: 到期且重新启动成功
    Failed --> Waiting: 信令仍在且流未结束时又有绘制
    Playing --> Idle: 停播
~~~

图中省略了主动断开时的统一 reset 和打开即失败时的再次退避。逐个读这四个函数。

- [begin 和 drawn](../../ECloudAssistant/Puller/UI/PlaybackHealth.h#L14) 用 now 设置 start、last。Waiting 的第一次 drawn 返回 true，Playing 的后续 drawn 返回 false 但仍刷新 last。两种情况都将 failures 清零。只有 begin 并不能清除连续失败次数。
- [check](../../ECloudAssistant/Puller/UI/PlaybackHealth.h#L21) 仅处理 Waiting、Playing。令 Δ=now−last，单位 ms。未结束且 Δ 小于对应阈值就继续等，否则转 Failed 并返回 true。下一次查 Failed 返回 false，避免同一状态反复报告。ended 为真可以跳过时间门槛。
- [cooldown 与 due](../../ECloudAssistant/Puller/UI/PlaybackHealth.h#L27) 设 k 为本次退避前的失败计数，等待 `D=250×2^min(k,4)` 毫秒，`retry=now+D`。然后 k 加一，最大 5。连续无首帧时依次等 250、500、1000、2000、4000、4000…，上限限制的是间隔。画出一帧后马上再断，下次又从 250 开始。
- [PublishHudUpdate](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L583) 先检查到期重开，再查健康。假设 5000 ms 发现失败，忽略 StopMedia 耗时，5250 到期。若每 200 ms 准时检查，5200 尚早，5400 才启动。实际还要加关闭、调度、连接、探流、等关键帧和绘制时间。GUI 卡住时检查本身也会推迟。

### 5.3 直连观看和遥操作分开追

|事件|直连直播|信令遥操作|
|---|---|---|
|检测到绘制失败|记录 display_stalled，[RetryLive](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L571) 防重入，停媒体、计算退避并记 media_retry|不从 RetryLive 重连控制通道，进入视频丢失判断|
|下一步|到期用保存的地址重启，仍失败则再次退避|检查信令未关闭、控制器、直播上下文，然后看绘制、结束和取帧三个信号|
|新绘制|Waiting 转 Playing，记录 first_draw|若之前 Failed、仍有信令对象且流未结束，[回调](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L77) 可先 begin 再 drawn。此时两个时刻相同，日志 ms 可为 0|
|主动离开|[Disconnect](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L155) 清重试地址和健康状态|还要解除信令回调并断开连接|

细读[视频丢失分支](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L597)。只要 drawLost、liveEnded、videoStalled 有一个满足，就用原子 exchange 抑制重复触发。videoStalled 还要求以前收到过视频、lastMs 为正、取帧间隔 **大于** 2000 ms。相比之下，Playing 的绘制间隔 **达到** 2000 ms 即失败。假如取帧一直很新，绘制仍可能单独触发。这里看不到 activeIndex_ 或 is_controller 条件，不能假定只有绿色边框那一格才会走到请求发送。请求能否生效还要看服务端和设备。

[TriggerEstop](../../ECloudAssistant/Teleop/TeleopController.cpp#L70) 清按键和覆盖输入，连接有效时发送 ESTOP_TRIGGERED。[ReleaseEstop](../../ECloudAssistant/Teleop/TeleopController.cpp#L82) 是单独的操作。新绘制回调在符合条件时清的是本地发送标志和 HUD 的 video_lost，不会发送解除、重新授权或恢复运动。若只有取帧停滞而健康状态仍为 Playing，普通 drawn 返回 false，也不能承诺 HUD 一定马上清掉。

[机器人侧检查](../../ENET/RobotSim/RobotSigClient.cpp#L566) 还会依据相机停滞、推流丢失调用 StopAndLatch。客户端发出请求、设备软件输出归零、实体车轮停止是三个需要分别取证的结果。客户端 GUI 定时器不能承担独立硬件保护的职责。

## 6. 完整案例：放大巡检画面后另一格停住了

**现场推演，未连接真机。** A、B 都在直播，A 在 t=1000 ms 画完第一张，t=1200 ms 双击放大 B。假设此后 A 仍每 40 ms 取到帧，但界面没有绘制 A。把以下时刻当作人为给定的检查点。

|时刻 ms|观察|按源码演算|
|---:|---|---|
|1000|A 新绘制|Playing，last=1000|
|1200|B 放大|A 外框隐藏，A 的播放器未被销毁|
|2999|A 最近取帧 2960，未 EOF|绘制间隔 1999，取帧间隔 39，均未触发|
|3000|假设此刻检查，取帧仍为 2960|绘制间隔 2000，取帧间隔 40。check 返回 true，videoStalled 为假|
|3000 以后|若 A 是直连|关闭这一路媒体并安排重试。若一直隐藏，重开也可能等不到首绘|
|3000 以后|若 A 是符合条件的遥操作会话|可能发出 ESTOP_VIDEO_LOST。恢复分屏、重新绘制也不能当成解除急停|

**怎样区分真断流？** 同时采集同一格的源端带时间码画面、服务端发布状态、客户端读包结果、取帧时刻、窗口可见性、pendingDraw_ 和 last。发布还在且取帧更新而 last 不动，先查渲染。读包已 EOF 且相同流的其他观看端也停止，优先查发布链路。若所有时间都更新而现场画面不动，再看相机是否重复输出同一张图。当前健康检查没有图像内容去重。

**落到真实设备。** 用隔离台架、静止设备和只读观察端，先给相机拍摄可见计时器与上下有标记的色卡，再同时记录四格显示与设备侧时间。跨机器比较前对齐时钟或拍进同一参考画面。另用仿真验证断流时的指令输出和锁存。现场验收还应对照底盘反馈、云台反馈及独立停机记录。本章不向运行中的机器人注入故障。

## 7. 三组可以复跑的实验

所有命令从项目根目录执行。A 重新编译当前渲染源码，B、C 使用工作区已有 Windows 程序，B 还使用已有 WSL 服务端。未核对二进制与源码是否逐字对应，结果分开记录。

### 7.1 A 组 · 从当前源码读回像素

Windows x64，MSVC、Python、Qt 6.12.1、FFmpeg 6.1 开发目录，有可用 OpenGL 3.3 的桌面会话。变量沿用第十二章命名。路径按安装位置替换。

~~~powershell
$env:QT12_ROOT = 'D:/SoftWare/Qt/6.12.1/msvc2022_64'
$env:FF12_ROOT = 'D:/SoftWare/ffmpeg-6.1'
python -B docs/实践/render13.py
~~~

[构建脚本](../实践/render13.py) 在临时目录调用 moc、rcc 和 cl，直接编译 OpenGLRender.cpp，用项目两份着色器生成最小资源包。[测试入口](../实践/render13.cpp#L56) 用派生类暴露受保护的清屏和标记，不改业务类。它绕过网络、解码、AVPlayer 定时器和真实多格布局。下表为本机实测，像素断言每通道容差 2。

|输入或动作|预期与实际|
|---|---|
|[模拟时钟](../实践/render13.cpp#L10)|4999/5000、1999/2000、ended、六次退避、恢复清零、两个状态实例互不改写，HEALTH PASS|
|322×180，步长 352/192/192，窗口 640×480|GL 3.3，DPR 1.75。宽度中点、高度 4% 处黑色，30% 处 (202,116,0)，70% 处 (53,139,255)|
|无新帧再读一次|videoDrawn 总数仍为 1|
|改为 320×240，连续上传两次再读|高度 4% 处变为 (202,116,0)，总数为 2。比例一致，原来这里的黑边消失|
|clearVideo 后读回|高度 30% 处变黑，计数仍为 2|
|[隐藏第一控件](../实践/render13.cpp#L91)，向两控件上传，处理事件|第二控件上边为黑，第一控件输出 `hidden count 2 pending 1`。重新显示并读回第一控件，颜色正确，计数变为 3，RENDER13 PASS|

隐藏时的数字是本机观察值，绘制时机受平台影响。测试没有等待隐藏两秒，也没有断言所有平台都必须压住隐藏窗口的绘制。可在 [paintGL](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L290) 下条件断点 `pendingDraw_`，记下 this 区分两个对象，再回到 [Repaint](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L95) 对比上传次数。

另将仓库的 [playback_health.cpp](../../ENET/tests/playback_health.cpp#L7) 在 Ubuntu 24.04 下用 g++ 单独编译，输出 `PLAYBACK PASS first-frame/draw-gap/retry/reset`。本机 ENET/build-media 下用 ctest 过滤 playback_health 没找到注册项，直接运行测试才有断言证据。

~~~bash
bin=$(mktemp)
g++ -std=c++17 ENET/tests/playback_health.cpp -o "$bin" && "$bin"
rm -f "$bin"
~~~

### 7.2 B 组 · 红色停推，蓝色接续

这次走真实 RTMP 协议、FFmpeg 解码和 Qt 绘制。两个发布进程先后使用同一个本机流名。[media_check.py](../../ops/media_check.py#L26) 生成 320×180、15 fps 的纯色 H.264 流。第一段确认红色后主动终止发布，看到 display_stalled 才启动蓝色。[顺序断言](../../ops/media_check.py#L43) 还要求播放器正常退出且蓝色发布者仍存活。

先在独立终端启动 [RtmpSvr](../../ENET/RtmpServer/main.cpp#L20)，仅绑定回环。这里要求 Windows 可访问 WSL 的 localhost，端口空闲。测试结束可直接 Ctrl+C 停止，本次运行另用 timeout 限时。

~~~powershell
wsl.exe -d Ubuntu-24.04 --exec timeout 120s ENET/build-media/bin/RtmpSvr 127.0.0.1 29613
~~~

另一 PowerShell 终端沿用 A 组两个环境变量。首次直接运行时缺少 RENDER RED，Qt 日志为空。下面将匹配版本的 DLL 与程序放在同一个新临时目录后复跑通过。空日志本身不足以断定是哪一个库缺失。命令保留日志供复核。

~~~powershell
$stage = Join-Path $env:TEMP ('stage13-'+[guid]::NewGuid())
New-Item $stage -ItemType Directory | Out-Null
Copy-Item ECloudAssistant/build-integrated/release/ECloudAssistant.exe -Destination $stage
Copy-Item "$env:FF12_ROOT/bin/*.dll" -Destination $stage
foreach ($m in 'Core','Multimedia','OpenGLWidgets','OpenGL','Widgets','Gui','Network') {
    Copy-Item "$env:QT12_ROOT/bin/Qt6$m.dll" -Destination $stage
}
$env:QT_QPA_PLATFORM_PLUGIN_PATH = "$env:QT12_ROOT/plugins/platforms"
$env:Path = "$env:QT12_ROOT/bin;$env:FF12_ROOT/bin;$env:Path"
$out = Join-Path $env:TEMP ('check13-'+[guid]::NewGuid())
python -B ops/media_check.py --full --viewer "$stage/ECloudAssistant.exe" --port 29613 --output $out
Get-Content "$out/qt.log" -Encoding utf8
~~~

[--check-gl](../../ECloudAssistant/main.cpp#L99) 只接受规定格式的回环 probe 地址。保留 `--full` 才走这个入口。它每 80 ms 尝试读回，避免窗口被遮挡时一直不绘制。红色要求 R>170、B<70、G<70，随后蓝色要求 B>170、R<70、G<70。测试确认内容切换，无法验证严格色彩精度。

本次 qt.log 节选，省略日志级别并简写颜色。

~~~text
20:18:30.394  GL context valid: true
20:18:33.949  first_draw ms=3505
20:18:33.954  RENDER RED
20:18:33.986  Demuxer 实时流中断/收到结束通知 r=-541478725
20:18:34.108  display_stalled
20:18:34.141  media_retry delay_ms=250
20:18:37.520  first_draw ms=3006
20:18:37.522  RENDER BLUE
20:18:37.522  QT RECOVERY PASS
~~~

从结束日志到停画报告只差 122 ms，符合 ended 可提前触发的分支。从停画报告到蓝色确认约 **3414 ms**，包含停旧流、等待、重新打开及读回。第二次 first_draw 的 3006 ms 从这次 begin 起算。日志时分秒来自[文件日志处理器](../../ECloudAssistant/main.cpp#L34)，健康检查用单调时钟，两种时间来源不要混算成精确分段指标。这是一次本机样本，不能承诺现场恢复时间，也没有测试信令、音频和实体设备。

### 7.3 C 组 · 三格布局与手动回归

沿用 B 组的程序目录，无需服务端。用同一个本地文件作为三个输入，专门隔离布局问题。

~~~powershell
$env:ECLOUD_LOG = Join-Path $stage 'grid.log'
$clip = Join-Path $stage 'grid.flv'
ffmpeg -nostdin -hide_banner -loglevel error -f lavfi -i testsrc2=size=320x180:rate=15:duration=3 -c:v libx264 -pix_fmt yuv420p $clip
Start-Process -FilePath "$stage/ECloudAssistant.exe" -ArgumentList "--multiview `"$clip`" `"$clip`" `"$clip`" --quit-after 4500" -Wait
Get-Content $env:ECLOUD_LOG -Encoding utf8
~~~

本机以隐藏启动方式运行，退出码 0，日志先显示 Tile 1，再显示 `count= 3 grid= 2 x 2`。这里的断言边界是初始化及退出。日志还有 ICC 和 QtMultimedia 后端警告，未做音频验收。若要手动检查，使用上面的可见窗口命令，延长样本和退出时间，换用不同颜色的三个文件。每次生成样本用新目录或新文件名。

|待做交互测试|建议断点和观察项|验收条件|
|---|---|---|
|单击第 2 格，再双击放大和恢复|[切焦点](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L308)、[放大判断](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L338)，看 activeIndex_、maximizedIndex_ 和各格 isVisible()|下标 1 获焦，放大后其他外框隐藏，再次双击显示全部|
|一格无效文件，两格正常|[打开结果](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L221)，记录每格 this、ok 和实际读包日志|分别确认好路有新图，坏路没有被 anyOk 掩盖为成功|
|退避期间关闭直连窗口|[Disconnect](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L155)、[due](../../ECloudAssistant/Puller/UI/PlaybackHealth.h#L32)|地址清空，旧会话不应再次起流|
|跨不同缩放显示器拖动|[视口换算](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L268) 查看 dpr 和四个入参|画面比例正确，四角标记完整，无左下角缩小|

### 跨层验算：色块顺序正确，颜色一定准吗？

第 9 章离线转换的红块取 Y=82、U=90、V=240。假定解码后仍是这三个字节，按[实际着色器](../../ECloudAssistant/UI/brown/fragment.fsh#L13)把计算放大到 0–255，色差为 U−127.5=−37.5、V−127.5=112.5。

- R = 82 + 1.13983 × 112.5 ≈ 210.23。
- G = 82 − 0.39465 × (−37.5) − 0.58060 × 112.5 ≈ 31.48。
- B = 82 + 2.03211 × (−37.5) ≈ 5.80。

理论结果约 (210,31,6)，仍明显偏红，能通过“红大于蓝 100”的顺序检查。这个算例没有测量显示器。若需验收颜色，应保存解码平面、量程和矩阵标记，用对应参考转换比对离屏读回值，再独立校验显示设备。不能凭红蓝没颠倒就认定没有色偏。

### 同样两秒，为什么一次提示卡顿、一次没有急停？

令末次绘制和末次取帧均在 1000 ms，已经 Playing，无 EOF。若检查正好发生在 3000 ms，[绘制状态机](../../ECloudAssistant/Puller/UI/PlaybackHealth.h#L21)已判失败，[取帧超时](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L602)的严格大于仍为假。这时 drawLost 自身也能参与急停判断，前提是信令未关闭、有遥操作对象且为直播。普通 URL 的[自动重试](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L586)要求没有信令对象。若还在 Waiting，绘制等待门限为 5000 ms。若 GUI 线程堵住，检查也会推迟。现场要保存末次取帧、绘制、检查、指令接收四个时刻，不能从一条 display_stalled 推导停车时刻。

## 8. 故障排查手册

[历史开发记录](../../开发问题记录.md#L76) 记载了旧版着色器、上下文、过滤和高 DPI 问题。当前分支已能看到对应处理。以下是按当前代码设计的复现与排查步骤，除第 7 节注明的实测外，不代表本次复现过旧故障。

### 8.1 有解码日志但第一帧一直黑

- **复现与定位**　在同一台机器先跑 A，再跑 B。在 [initializeGL](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L140) 看函数表初始化和 program 日志，在 [槽](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L75) 看 isValid()。若连 GL context valid 都没有，先查进程退出、Qt 平台插件和 DLL。若跳过上传，查上下文和 stop_。若上传成功却没有视频信号，查绘制条件和 GL 错误。
- **原因与处理**　上下文版本不匹配会让函数初始化失败，漏打包着色器会让程序无法链接。先恢复匹配的 Qt 部署，核对 [默认版本](../../ECloudAssistant/main.cpp#L79) 和 [资源名](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L152)。A 用独立资源包，因此 A 成功仍不能排除应用打包问题。
- **验证与预防**　要求 A 的上下两点颜色通过，B 也报告红蓝顺序。在发布包回归中保留这两层检查，建议把编译或链接失败转成明确的初始化失败状态。

### 8.2 画面倾斜、颜色颠倒或黑色发灰

- **复现与定位**　对比 320×240 和 322×180，观察整行是否逐渐错位。只在带填充样本出错就对照 [上传参数](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L321)。轮廓正确但颜色错，分别核对 U、V 基址、[纹理单元](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L277) 和 [颜色矩阵](../../ECloudAssistant/UI/brown/fragment.fsh#L19)。
- **原因与处理**　逐行偏差会累积，矩阵错误通常整幅一致。前者统一平面格式、对齐和行距，后者先用已知色块排除 U/V 互换，再根据源的量程及颜色描述选择转换参数。这一动态选择是改进建议。
- **验证与预防**　保持角落、上下两块、黑白阶梯和中性灰测试图。加入多种填充、色彩范围及运行中变分辨率的回归，避免只测整齐的 1920 宽输入。

### 8.3 放大后后台格反复重连，或者多格同时卡住

- **复现与定位**　在隔离的只读直播实验里，先确认两路持续绘制，双击放大一格超过 2 秒再恢复。分别检查 [隐藏动作](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L354)、每路 last、last_video_frame_ms_、ended、[定时器回调](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L583) 的实际间隔。若多格同时不动，暂停调试器查看 GUI 是否在 [join](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L105) 或 GL 上传中。
- **原因与处理**　仅隐藏格停画可能来自窗口调度。短期先恢复分屏并检查源和画面。改进时给只读后台格单列可见性策略，媒体仍应检查 EOF 和取帧，恢复可见后重新等新绘制。若是共享 GUI 阻塞，先分段计时，再考虑异步关闭旧会话并用会话编号隔离迟到回调。
- **验证与预防**　重复放大和恢复，同时独立停止一路发布。要求能区分主动隐藏与真实 EOF，正常格继续更新。建议给日志增加 tile、会话编号、可见性与最近取帧时间。当前 first_draw 等日志没有完整的逐格关联信息。

### 8.4 蓝色已出现，设备仍显示急停

- **复现与定位**　在仿真中分别观察 [本地 video_lost](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L82)、[状态角标](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L407)、信令请求和设备锁存。先确认是同一台设备、同一会话。B 组纯媒体实验没有控制连接，无法复现设备锁存。
- **原因与处理**　恢复视频只证明重新获得部分观察能力，设备可能仍处于锁存或当前用户只有观察权。保留锁存，按现场授权流程单独确认设备安全、控制权及解除结果，避免旧输入自动生效。
- **验证与预防**　在隔离仿真检查恢复首帧不会自动触发 RELEASED，也不会重放旧控制。回归中分别断言 HUD、设备软件输出、控制授权和重新输入。实车验收另看执行机构反馈。

## 9. 对照简历与面试

对照 [Resume.pdf](../../Resume.pdf) 中当前项目的描述。以下按可展示的实现拆解，代码能说明功能存在，个人贡献范围仍需提交记录、设计过程或本人能复述的调试证据支持。

|简历表述|现场可讲的实现和难点|验证与追问边界|
|---|---|---|
|多路视频渲染、客户端渲染模块|[多实例布局](../../ECloudAssistant/Puller/UI/MultiViewWgt.cpp#L161) 加上各自的播放状态，活动格控制本地输入。难点是独立媒体状态共用 GUI|C 证明三格初始化。追问四路满载帧率时需要单独测 CPU、GPU、队列和每格出帧分布|
|OpenGL 上传 Y/U/V，片元着色器转 RGB|从 [三次上传](../../ECloudAssistant/Puller/Render/OpenGLRender.cpp#L321) 讲到 [矩阵](../../ECloudAssistant/UI/brown/fragment.fsh#L19)，现场算出色块读数，解释行距和上下翻转|A 有当前源码像素证据。追问色准时说明固定系数和量程限制|
|FFmpeg 解码和时间戳追帧|接回[第十二章](12-解封装、音视频线程与低延迟播放.md)，解释选帧、单槽替换和待绘标记的区别|B 有断开和再绘制证据。无法据此推出采集到屏幕延迟或总丢帧率|
|视频断流时机器人零速与云台锁定|[客户端请求](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L603) 与[机器人本地保护](../../ENET/RobotSim/RobotSigClient.cpp#L572) 分开讲，恢复和解除分离|本章未验证真机停车。仿真结果不能替代硬件反馈，录像索引与定位留到第十四章|

### 高频问题与进一步追问

**1. GPU 为什么只画两个三角形就能显示几百万个像素？** 顶点定义矩形边界，光栅化产生覆盖区域的片元，每个片元按插值得到的坐标读三张纹理。追问放大为什么没增加细节，可以解释线性过滤只是混合已有样本。

**2. 已经在 GUI 线程，为什么还要 makeCurrent？** 线程负责执行，当前上下文决定 GL 调用作用于哪套状态。多格切换后尤其不能假定上一次绑定的就是这一格。追问析构时怎么处理，回到 freeTex、缓冲删除和上下文有效性分支。

**3. videoDrawn 能当视频帧率吗？** 它能统计有新上传且经过错误检查的绘制事件。多次上传可能合并，普通重绘不计入。追问真实延迟，需要源帧标识、各阶段时间和显示端独立观测。只看 first_draw 还缺采集时刻。

**4. 为什么不用固定间隔一直重连？** 短暂中断希望较快重试，长故障要限制请求频率。当前退避有上限，没有随机抖动，多格同时掉线可能集中重试。追问每次只成功一帧就断，可建议连续稳定一段时间再完全清零失败计数，并单独统计反复抖动。

**5. 四路都卡，先加线程还是换显卡？** 先看四路读包、取帧、GUI 事件等待、上传、绘制、关闭耗时分别在哪里增长。若 GUI 等 join 占主导，换显卡没有解决等待关系。若上传成为瓶颈，再评估降低后台源分辨率、减少无效上传或异步传输，比较优化前后的尾延迟和内存。

**6. 面试官说“测试都 PASS 了，为什么不能承诺断流后 250 ms 恢复？”** 250 ms 只到第一次重试的最早允许时刻。本机日志从 display_stalled 到蓝色确认约 3.414 秒。换网络、关键帧间隔或探流行为都可能改变结果。要作性能承诺，应固定测量起止点，按故障类型重复采样并报告失败次数和分位数。

### 一分钟复述与自测

> 播放线程把选中的帧放入单槽，GUI 取到后在对应窗口的 OpenGL 上下文上传三张单通道纹理。两个三角形覆盖等比例视口，片元着色器采样并转换成 RGB。每格独立记录新绘制时间。一直等不到首帧、播放中停画或流已结束，都能引起健康状态变化。直连媒体按退避重试，遥操作另外检查取帧停滞并请求急停。验证时我会同时看像素、日志和设备状态，分别回答画了什么、何时恢复、是否允许控制。

- [ ] 不看源码画出两次合并发生在哪里，指出哪一次会进入直播丢帧计数。
- [ ] 手算 322×180 三平面的有效字节和带填充跨度，解释为什么上下两个像素比一个中心点更有用。
- [ ] 解释 ACTIVE、OBS、ESTOP 与窗口可见性的关系。
- [ ] 用 4999、5000、1999、2000 和 ended 走一遍状态机，说明为什么重绘旧图不会续期。
- [ ] 从红蓝日志重算两个时间差，指出仍缺哪几项真实设备证据。

下一章沿 [HandleStartStream 挂载预设录像路径](../../ECloudAssistant/Puller/UI/AVPlayer.cpp#L1120) 回到压缩包，比较机器人、服务端与客户端三处录像，继续追时间索引怎样定位到可解码的起点。

[上一章 · 解封装、音视频线程与低延迟播放](12-解封装、音视频线程与低延迟播放.md) · [课程目录](../项目学习指南.md) · [下一章 · 三处录像与关键帧定位](14-三处录像与关键帧定位.md)
