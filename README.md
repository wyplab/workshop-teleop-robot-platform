# 危化车间遥操作机器人平台

针对危化品车间与高压配电房"人员进入受限"场景的机器人遥操作平台原型（工业局域网环境）：机器人端采集编码推流并接收速度/云台指令，服务端完成设备接入、流协商与媒体分发，客户端实现多路视频渲染、遥操作与录像回放。

## 架构

```mermaid
flowchart LR
    subgraph 机器人端（Linux / WSL）
        A1[RosRobot rclcpp 订阅 camera/image_raw] --> A2[RobotCameraPusher FFmpeg H.264 编码]
        A3[WorkshopRenderer 仿真相机] --> A2
        A2 --> A4[RtmpPublisher 自研 RTMP 推流]
        A5[RobotSigClient + TeleopSafety 看门狗/急停] --> A6[/cmd_vel 与 /gimbal/cmd_vel 发布/]
    end
    subgraph 服务端（Linux / WSL）
        B1[SigSvr 信令：注册/协商/遥操作/急停/录像/设备列表]
        B2[RtmpSvr 媒体：单 GOP 缓存 · 多订阅复制 · FLV 分段录像]
    end
    subgraph 客户端（Windows / Qt 6）
        C1[Puller 拉流：AVDEMuxer → AVPlayer → OpenGL Y/U/V 渲染]
        C2[Teleop 键鼠/手柄 → 50Hz Velocity/Gimbal]
        C3[Pusher 屏幕/音频采集推流]
    end
    A4 --> B2 --> C1
    A1 --> B1
    C2 --> B1 --> A5
    C1 <--> B1
```

- **信令**：TCP 长连接，`包头(len)+命令字` 定长结构，粘包拆包、心跳超时判定、断线重连恢复订阅
- **媒体**：自研 RTMP 协议栈（握手 / 四种块头 / AMF0），服务端不转码，旁路无转码落盘 FLV + 分段时间索引
- **安全**：双端看门狗分级降速（200ms）/ 归零锁云台（500ms），指令超时与视频断流触发急停

## 仓库地图

| 目录/文件 | 内容 |
|---|---|
| `common/teleop_protocol.h` | 信令线上协议**单一来源**（三端同源编译，`static_assert` 钉住取值与总长） |
| `ECloudAssistant/` | Qt6 客户端（qmake）：Codec/Net/Pusher/Puller/Teleop/UI 六模块 |
| `ENET/RtmpServer/` | RTMP 媒体服务（会话分发、GOP 缓存、FLV 分段录像） |
| `ENET/SigServer/` | 信令服务（含仿真停车探测 SimHandoff） |
| `ENET/RobotSim/` | 机器人端：仿真车间 + `RosRobot.cpp` 真实 ROS2 节点（`BUILD_ROS_ROBOT=ON`） |
| `ENET/EdoyunNet/` | epoll/Reactor 网络库（EventLoop/Channel/定时器/缓冲） |
| `ENET/LoginServer/`、`ENET/LoadBanceServer/` | 登录链（LB 8523 → Login 9867 → Sig 6539），教学遗留模块 |
| `ENET/tests/` + `ops/` | 31 项 CTest 回归 + 预检/压测/时延/遥测运维脚本 |
| `docs/` | 项目课程（01–19 章）、面试题库、离线实验脚本 |
| `run_demo.bat` / `stop_demo.bat` | 一键演示（WSL 服务端 + Windows 客户端） |
| `verify_teleop.py` | 离线回归（看门狗/急停证据/交接/指令窗口，18/18，无需设备） |
| `verify_shared.py` / `shared/check.cpp` / `event_clip.py` / `test_event_clip.py` | 外部工作台（`../企业级项目研发工作台`）证据链工具；工作台缺失时 preflight 自动跳过、`test_event_clip` 预期失败，属已知状态 |

## 简历宣称 → 代码映射

| 简历条目 | 主体代码 |
|---|---|
| 采集编码推流（cv_bridge → 编码线程、SPS/PPS、零延迟、队满丢旧帧） | `ENET/RobotSim/RosRobot.cpp`、`RobotCameraPusher.cpp`、`main.cpp` |
| RTMP 协议栈（握手、四种块头、AMF0、序列头+元数据） | `ECloudAssistant/Pusher/rtmp/`（发布端）、`ENET/RtmpServer/`（服务端） |
| 信令协议设计（包头/命令字、拆包、心跳、重连恢复） | `common/teleop_protocol.h`、`ENET/SigServer/SigConnection.cpp` |
| epoll + Reactor 服务并发（通道对象、指针缓冲、定时器队列） | `ENET/EdoyunNet/`、`ENET/SigServer/SigServer.cpp` |
| 会话分发（按流路径、引用计数、GOP 缓存秒开、慢消费者） | `ENET/RtmpServer/RtmpSession.cpp`、`RtmpServer.cpp`、`AsyncRecorder.h`、`FlvRecorder.cpp` |
| 遥操作链路（50Hz 定频、序列号新鲜度、超时/断流零速锁云台） | `ECloudAssistant/Teleop/`、`ENET/RobotSim/TeleopSafety.cpp`、`RobotSigClient.cpp` |
| 拉流渲染回放（Y/U/V 三平面、PTS 丢帧、分段索引 Seek） | `ECloudAssistant/Codec/AVDEMuxer.cpp`、`Puller/UI/AVPlayer.cpp`、`Puller/Render/OpenGLRender.cpp`、`UI/brown/fragment.fsh` |

逐条源码走读与故障实操见 `docs/项目课程/18-简历逐条核验.md`。

## RTMP 双端实现说明

发布端（`ECloudAssistant/Pusher/rtmp/`，RobotSim 经 `RobotRtmp` 静态库复用）与服务端（`ENET/RtmpServer/`）各自维护一套 RTMP 协议实现，会话层职责不同（推流协商 vs 多订阅分发），**不共享代码**。其中纯编解码三件（`amf` / `RtmpChunk` / `RtmpHandshake`）两端语义一致，已逐行核对：

- 握手实现完全相同；块流解析的四种块头、扩展时间戳、RTMP 1.0 fmt=3 时间戳还原逻辑两端一致
- 差异仅为各自的网络缓冲层 include 路径（客户端 Net / 服务端 EdoyunNet）与注释密度
- 整改中从服务端向客户端回移了两处加固：ECMA 数组 4 字节长度字段的半包边界检查、`decodeObject` 键值循环的字节记账（`size >= 2` 门限 + `size -= ret`）

两端互验：`media_regression` 系列直接编译服务端 `amf.cpp + FlvRecorder.cpp`，`cloud_regression` 链接客户端侧 `RobotRtmp`，31 项 CTest 覆盖两条实现；端到端由 `run_demo.bat` + `ops/media_check.py` 验证。（对照生产：真实产线服务端通常直接部署 SRS 等成熟流媒体服务，双端自研是本项目的学习前提。）

## 快速开始

```bash
# 0) 服务端构建 + 全量回归（WSL Ubuntu-24.04，31 项 CTest）
wsl -d Ubuntu-24.04 -- bash ENET/tests/check_media.sh
# 含 ROS2 端（BUILD_ROS_ROBOT=ON，构建 RosRobot + ros_check 探针）
wsl -d Ubuntu-24.04 -- bash docs/实践/regression17.sh

# 1) 一键演示：WSL 起 RtmpSvr+SigSvr+RobotSim，Windows 起客户端直连
run_demo.bat            # 或 run_demo.bat --record 开启服务端录像
# 登录链演示（客户端默认登录路径 127.0.0.1:8523）
wsl -d Ubuntu-24.04 -- bash ENET/demo/start_servers.sh --with-login

# 2) Windows 离线回归（无需设备）
python -B verify_teleop.py    # OFFLINE PASS 18/18
python -B ops/preflight.py    # 预检 + 小型编译回归
```

客户端构建（MSVC + Qt 6.12.1 + FFmpeg 6.1，**输出目录不要含空格**）：

```powershell
powershell -File ops/build_console.ps1 -QtHome D:/SoftWare/Qt/6.12.1/msvc2022_64 `
  -VcVars "D:/SoftWare/Visual Studio 2022/VC/Auxiliary/Build/vcvars64.bat" `
  -FFmpegHome D:/SoftWare/ffmpeg-6.1 -Output C:/build/ecloud
```

## 构建矩阵

| 目标 | 构建系统 | 说明 |
|---|---|---|
| RtmpSvr / SigSvr / RobotSim / 测试 | CMake（WSL） | `cmake -S ENET -B build-media -DBUILD_TESTING=ON` |
| LoginSvr / LoadBanceSvr | CMake（WSL） | 链接 mysqlclient，运行时内存数据兜底，无需 MySQL 服务 |
| RosRobot（ROS2 Jazzy） | CMake（WSL） | `-DBUILD_ROS_ROBOT=ON`，需 source `/opt/ros/jazzy/setup.bash` |
| ECloudAssistant 客户端 | qmake + MSVC | 见上节 `build_console.ps1`；`Preview/preview.pro` 为独立小工具 |

运行时布局：`run_demo.bat` 启动的 EXE 取自 `build-integrated/release`，`QT_PLUGIN_PATH` 指向 `build-msvc/release`（Qt DLL 与插件源，两个影子构建目录各司其职）。
