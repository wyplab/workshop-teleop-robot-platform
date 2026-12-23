#ifndef _ROBOT_SIG_CLIENT_H_
#define _ROBOT_SIG_CLIENT_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "../EdoyunNet/EventLoop.h"
#include "../EdoyunNet/TcpConnection.h"
#include "../SigServer/define.h"
#include "TeleopSafety.h"
#include "SimRobot.h"
#include "RobotCameraPusher.h"

class RobotSigConnection;

// 机器人端主控制器：
// - 连接 SigServer（断线自动重连，支持 30 秒宽限期恢复）
// - 50Hz 固定周期：本地看门狗巡检 + 差速底盘/云台运动学步进
// - 10Hz 遥测回传：向服务端上报 RobotState_body
// - 收到 CREATESTREAM 时启动 FFmpeg RTMP 摄像头推流，DELETESTREAM(0) 时停止
class RobotSigClient
{
public:
    struct Config
    {
        std::string sig_ip = "127.0.0.1";
        uint16_t    sig_port = 6539;
        std::string code = "robot01";
        std::string rtmp_base = "rtmp://127.0.0.1:1935/live";
        std::string record_dir = "/tmp/robot_records";
        RobotCameraPusher::FrameProvider camera_frame;
        std::function<void(const TeleopSafety::Output&)> publish_motion;
        int64_t     video_timeout_ms = 1000;
        bool        no_video = false;
        int64_t     cmd_timeout_ms = 500;
        int64_t     drop_video_after_ms = 0;
    };

    explicit RobotSigClient(const Config& cfg);
    ~RobotSigClient();

    // Registration ACK only; not a stream, control grant or motion confirmation.
    bool IsRegistered() const { return registered_.load(); }
    uint64_t RejectedJoins() const { return rejected_joins_.load(); }
    void Start();
    void Stop();

    // 供 RobotSigConnection 回调
    void OnConnected(std::shared_ptr<RobotSigConnection> conn);
    void OnDisconnected();
    void OnJoinReply(ResultCode result);
    void OnCreateStream(const std::string& suggestedUrl);
    void OnDeleteStream(int remainPullers);
    void OnVelocity(const Velocity_body& body);
    void OnGimbal(const Gimbal_body& body);
    void OnEstop(const Estop_body& body);
    void OnRecordCtrl(const RecordCtrl_body& body);

private:
    static const char* ReasonName(uint8_t reason);
    static std::string RecordTimestamp(const std::string& directory);
    static int ConnectTcp(const std::string& ip, uint16_t port);
    void ControlLoop();
    void ConnectLoop();
    void SendTelemetry();

    friend class RobotSigConnection;
    Config cfg_;
    EventLoop loop_;
    TeleopSafety safety_;
    std::shared_ptr<const WorkshopWorld> world_;
    SimRobot robot_;
    std::unique_ptr<RobotCameraPusher> camera_;

    std::atomic<bool> stop_{false};
    std::atomic<bool> registered_{false};
    std::atomic<uint64_t> rejected_joins_{0};
    std::atomic<bool> streaming_{false};
    std::atomic<int64_t> stream_start_ms_{0};
    std::atomic<bool> video_lost_latched_{false};

    mutable std::mutex conn_mutex_;
    std::shared_ptr<RobotSigConnection> conn_;

    std::unique_ptr<std::thread> control_thread_;
    std::unique_ptr<std::thread> connect_thread_;
};

#endif
