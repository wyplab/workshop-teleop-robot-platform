# RTMP 服务端录像与故障回归

从 Cloud Teaching Assistant 根目录运行 PowerShell。首次使用或修改服务端后，构建并测试。

```powershell
wsl.exe -d Ubuntu-24.04 -- bash ENET/tests/check_media.sh
```

脚本使用 ENET/build-media，构建 RtmpSvr、SigSvr、RobotSim 和全部回归目标，运行 31 项 CTest。需要原有 Ubuntu CMake、C++、FFmpeg 开发库、OpenCV 和 EGL 环境。Windows 脚本打开 build-integrated 下的新客户端，复用 build-msvc/release 里的 DLL 和 Qt 插件，旧 EXE 保留。

- 双击 run_demo.bat 启动普通演示。加参数运行 `.\run_demo.bat --record` 开启服务端录像，按 60 秒后的首个关键帧分段。文件在 ENET/demo/records，需自行管理磁盘空间。
- 使用 `.\stop_demo.bat` 停止演示，等待录像收尾。关闭客户端窗口不会自动停止服务端。
- 查看 ENET/demo/logs/rtmp.log 中的 slow_consumer、record_gap、index_commit 事件。

## 行为与边界

每个开启录像的发布会话有一个写盘线程，队列最多 512 项、16 MiB 计费负载。共享媒体数据，按入队顺序写盘。队满时停止接收该次录像，尽量写完已接受的数据，继续直播。写盘失败时停止该次录像，重新发布后开启新录像。打开文件和关闭时等待线程仍有同步耗时。临时索引写完再替换正式索引，无法保证断电零丢失。

RTMP 服务端按连接检查待发送字节、包数和最老包年龄。新包使队列超过 8 MiB、500 包，或入队时最老包已超过 2 秒，关闭该连接。没有新包时不主动巡检。机器人端仍使用自研发布器和 SendAndFlush。

## 自动化测试

CTest 分别验证队列上限与顺序、部分写入和不可写重试、慢连接隔离、积压超时、关键帧分段与关闭排空、录像溢出、打开及索引失败、进程文件大小受限。测试只对自身设置文件大小限制，不填满物理磁盘。单项复测示例：

```powershell
wsl.exe -d Ubuntu-24.04 -- ctest --test-dir ENET/build-media -R media_overflow -V
```

## 故障注入方法与通过条件

以下用例由 [media_regression.cpp](media_regression.cpp) 实现。每项运行在独立进程中，CTest 为每项设置 15 秒超时。队列测试使用缩小的容量，以便稳定触发边界。

| CTest 用例 | 如何复现 | 通过条件 |
|---|---|---|
| `media_queue` | 设置 3 包、8 字节上限，从非零偏移入队，最后关闭对端 | 超限被拒绝，收包内容与顺序正确，发送完成后待发字节归零，对端关闭后返回错误 |
| `media_partial` | 缩小非阻塞套接字发送缓冲区，写入 64 KiB 且对端不读 | 短写只扣除已发字节，再次遇到不可写时计数不变，释放的容量可复用 |
| `media_slow` | 同时创建两条连接，仅向不读取的一端连续发送大包 | 慢连接触发拒绝后，健康连接仍能收满 5 字节 |
| `media_timeout` | 制造积压，等待 2,050 ms 后再入队 1 字节 | 新入队触发超时拒绝，另一连接仍可收包 |
| `media_rotation` | 以 500 ms 间隔写入关键帧，按 1 秒切段，连续关闭两次，再尝试创建同名分段 | 第二段起止时间和关键帧索引正确，重复关闭无错，同名文件被拒绝 |
| `media_overflow` | 将队列负载上限设为 6 字节，依次提交 6、7、6 字节 | 上报失败，文件只含 FLV 头及第一帧，后续包没有接着写入 |
| `media_index_failure` | 先打开不存在的目录，再用同名目录占住临时索引路径 | 两次故障均被识别，没有发布无效索引 |
| `media_disk_limit` | 只将测试进程的 `RLIMIT_FSIZE` 设为 16 字节 | 写入或收尾失败，录像器报告错误，未生成正式索引 |

从项目根目录复测三轮，任一用例失败后可在输出中查看该用例日志。

```powershell
wsl.exe -d Ubuntu-24.04 -- ctest --test-dir ENET/build-media -R "^media_" --repeat until-fail:3 --parallel 4 --output-on-failure
```

上述用例使用合成数据。使用真实编码流进行的分段解码与索引核对另见[开发问题记录第十八节](../../开发问题记录.md)。

## 合并后复测（2026-12-14）

从项目根目录执行。上面的 `check_media.sh` 已包含原有 8 项媒体测试、20 项移植测试、2 项 Cloud 专项测试和 1 项 Linux 跨进程测试。后者使用本机临时端口和独立 SigSvr 进程，替代相机输入。下列命令分别测试离线逻辑和真实 Qt 断流恢复。离线检查需要 Python、g++ 和 FFmpeg。

```powershell
python -B ops/preflight.py
# 在一个单独的 PowerShell 窗口运行 RTMP 测试服务，结束后 Ctrl+C
wsl.exe -d Ubuntu-24.04 -- ENET/build-media/bin/RtmpSvr 127.0.0.1 21935
```

在第二个 PowerShell 窗口执行。红、蓝测试流只用于检测播放恢复，不涉及机器人发布器。

```powershell
$env:QT_PLUGIN_PATH = (Resolve-Path ECloudAssistant/build-msvc/release).Path
$env:Path = "$env:QT_PLUGIN_PATH;$env:Path"
$out = "ENET/build-media/gl-" + [guid]::NewGuid().ToString("N")
python -B ops/media_check.py --full --viewer ECloudAssistant/build-integrated/release/ECloudAssistant.exe --port 21935 --output $out
```

## 用 SQLite 查找录像关键帧

在 `run_demo.bat --record` 和 `stop_demo.bat` 完成后、下一次启动覆盖日志前，导入该轮日志。每次用新的数据库。日志行号是观测序号，原指令序号保存在 `last_cmd_seq`。数据库时间为导入时间。导入器只读取 RobotSim 周期状态行，无法还原两条采样之间的变化。

```powershell
$db = "ENET/build-media/robot-" + [guid]::NewGuid().ToString("N") + ".sqlite"
python -B ops/journal.py import-robot ENET/demo/logs/robot.log $db
python -B ops/journal.py list $db
Get-ChildItem ENET/demo/records/*.idx
```

先核对同轮录像文件名、事件编号和相对于录像起点的毫秒数，再执行 `python -B ops/journal.py bind $db 事件编号 索引路径 相对毫秒数`。用 `python -B ops/journal.py lookup $db 事件编号` 复查文件、段内起播时间及字节偏移。缺少统一时钟时仅做手动绑定。单段 FLV 缺少索引时可执行 `python -B ops/journal.py recover 文件路径`，它只扫描完整标签并另存 `.recovered.idx`。
