# ROS 2 相机和底盘接入

在项目根目录的 Ubuntu 24.04 / ROS 2 Jazzy 环境中构建。ROS 目标使用 `rclcpp`、`cv_bridge`、`sensor_msgs`、`geometry_msgs`、OpenCV 和原有 FFmpeg 开发库。仿真车间使用 Mesa 无窗口 OpenGL 渲染，构建时还需要 EGL、OpenGL、GLU 开发库。

```bash
source /opt/ros/jazzy/setup.bash
cmake -S ENET -B ENET/build-linux -DBUILD_ROS_ROBOT=ON
cmake --build ENET/build-linux --target RosRobot SigSvr RtmpSvr -j4
```

在两个终端分别运行以下服务。服务已启动时可直接复用。

```bash
ENET/build-linux/bin/RtmpSvr
```

```bash
ENET/build-linux/bin/SigSvr
```

第三个终端启动 ROS 机器人端。以下示例使用设备码 `ros01`，将相机和底盘映射到驱动的话题名；连接控制台时选择相同设备码。

```bash
source /opt/ros/jazzy/setup.bash
ENET/build-linux/bin/RosRobot --ros-args -p device_code:=ros01 \
  -r camera/image_raw:=/camera/image_raw -r cmd_vel:=/cmd_vel
```

| 默认话题 | 消息类型 | 数据 |
|---|---|---|
| `camera/image_raw` | `sensor_msgs/msg/Image` | 订阅原始图像。通过 cv_bridge 转为 BGR8，回调保留最新一帧，编码线程缩放至 640×360 并转换为 YUV420P，以最高 25 fps 推流。 |
| `cmd_vel` | `geometry_msgs/msg/Twist` | 50 Hz 发布。线速度使用 `linear.x`（m/s），转向使用 `angular.z`（rad/s）。 |
| `gimbal/cmd_vel` | `geometry_msgs/msg/Twist` | 水平和俯仰角速度分别使用 `angular.z`、`angular.y`（rad/s），零值表示停止转动。 |

仿真与 ROS 相机共用同一条发布链路。FFmpeg 编码 H.264 后，机器人端从编码配置提取 SPS/PPS，通过项目的 `RtmpPublisher` 完成握手、建流和发布。收到发布成功回执后，首个 IDR 前先发视频元数据和 AVC 序列头。视频包保留编码时间戳，机器人本地录像复用同一份编码输出。

控制台申请观看后，机器人端才连接 RTMP 服务。默认指令超时为 500 ms，相机或推流停滞超时为 1000 ms，可通过 `cmd_timeout_ms` 和 `video_timeout_ms` 修改。触发停机后两个指令话题都输出零；恢复图像并显式解除急停后可再次操控。控制台的机器人速度与云台角度来自指令驱动的模型估计，实际运动反馈仍需对接底盘里程计和云台驱动。

跨主机部署时通过 `-p sig_ip:=<信令服务器地址>` 连接；给 `SigSvr` 的第三个位置参数传入机器人端与控制端均可访问的 RTMP 基址。无 ROS 环境可继续使用 `RobotSim` 和原有的 `run_demo.bat`。

直播服务仅为晚加入的观众补发元数据及编解码序列头，视频从订阅后的下一个 H.264 关键帧开始；已在观看的客户端继续接收当前帧。
