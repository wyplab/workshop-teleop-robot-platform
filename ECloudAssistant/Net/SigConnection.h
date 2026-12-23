#ifndef SIGCONNECTION_H
#define SIGCONNECTION_H
#include <functional>
#include <atomic>
#include <cstdint>
#include <memory>
#include "BufferReader.h"
#include "TcpConnection.h"
#include <QtGlobal>
#include <QScreen>
#include <QCursor>
#include <QStringList>
#include "AV_Queue.h"

struct packet_head;
struct RobotState_Body;
struct RecordCtrl_Body;
class IControlledAgent;

class SigConnection : public TcpConnection
{
public:
    enum UserType
    {
        CONTROLLED, //被控端
        CONTROLLING //控制端
    };
    enum State
    {
        NONE,
        IDLE,
        PULLER,
        PUSHER
    };

    // autoJoin=false 允许调用方先注册回调再调 Start()，避免本机回环下的回调竞态
    SigConnection(TaskScheduler* scheduler,
                  int sockfd,
                  const QString& code,
                  const UserType& type = CONTROLLED,
                  bool autoJoin = true,
                  const QString& selfCode = QString());
    virtual ~SigConnection();

    // 当构造时 autoJoin=false 时调用，发送 JOIN 注册到信令服务器
    void Start();

    inline bool isIdle() const { return state_.load() == IDLE; }
    inline bool isPusher() const { return state_.load() == PUSHER; }
    inline bool isPuller() const { return state_.load() == PULLER; }
    inline bool isNone() const { return state_.load() == NONE; }

    QString GetSelfCode() const { return self_code_; }
    QString GetTargetCode() const { return code_; }

    // 遥操作指令：由定频控制循环调用，进程级单调递增 seq，服务端按最新生效
    void SendVelocity(float linear, float angular);
    void SendGimbal(float pan, float tilt);
    void SendEstop(uint8_t state, uint8_t reason);
    void SendRecordCtrl(uint8_t action, const std::string& tag = std::string());
    void SendListDevices();

    // 控制端稳态单调时钟（ms），与包内 timestamp 同源，便于计算 RTT
    static int64_t SteadyNowMs();

    using StopStreamCallBack = std::function<void()>;
    using StartStreamCallBack = std::function<bool(const QString& streamAddr)>;
    using RobotStateCallBack = std::function<void(const RobotState_Body&)>;
    using RecordStatusCallBack = std::function<void(const RecordCtrl_Body&)>;
    using DeviceListCallBack = std::function<void(const QStringList&)>;
    using DisconnectCallBack = std::function<void()>;

    inline void SetStartStreamCallBack(const StartStreamCallBack& cb) { startStreamCb_ = cb; }
    inline void SetStopStreamCallBack(const StopStreamCallBack& cb) { stopStreamCb_ = cb; }
    inline void SetRobotStateCallBack(const RobotStateCallBack& cb) { robotStateCb_ = cb; }
    inline void SetRecordStatusCallBack(const RecordStatusCallBack& cb) { recordStatusCb_ = cb; }
    inline void SetDeviceListCallBack(const DeviceListCallBack& cb) { deviceListCb_ = cb; }
    inline void SetDisconnectCallBack(const DisconnectCallBack& cb) { disconnectCb_ = cb; }
    inline void SetControlledAgent(std::shared_ptr<IControlledAgent> agent) { controlled_agent_ = std::move(agent); }

protected:
    bool OnRead(BufferReader& buffer);
    void OnClose();
    bool HandleMessage(BufferReader& buffer);

private:
    qint32 Join();
    qint32 obtainStream();

    void doJoin(const packet_head* data);
    void doPlayStream(const packet_head* data);
    void doCtreatStream(const packet_head* data);
    void doDeleteStream(const packet_head* data);
    void doHeartbeat(const packet_head* data);
    void doVelocity(const packet_head* data);
    void doGimbal(const packet_head* data);
    void doEstop(const packet_head* data);
    void doRobotState(const packet_head* data);
    void doRecordCtrl(const packet_head* data);
    void doDeviceList(const packet_head* data);

private:
    void doMouseEvent(const packet_head* data);
    void doMouseMoveEvent(const packet_head* data);
    void doKeyEvent(const packet_head* data);
    void doWheelEvent(const packet_head* data);

private:
    void StartHeartbeat();
    void StopHeartbeat();

private:
    std::atomic<bool> quit_;
    std::atomic<State> state_;
    QString code_;       // CONTROLLED: 自身设备码；CONTROLLING: 目标设备码
    QString self_code_;  // 本连接注册到 SigServer 的身份码
    const UserType type_;
    QScreen* screen_ = nullptr;
    StopStreamCallBack stopStreamCb_ = []() {};
    StartStreamCallBack startStreamCb_ = [](const QString&) -> bool { return true; };
    RobotStateCallBack robotStateCb_;
    RecordStatusCallBack recordStatusCb_;
    DeviceListCallBack deviceListCb_;
    DisconnectCallBack disconnectCb_;
    std::shared_ptr<IControlledAgent> controlled_agent_;
    std::unique_ptr<std::thread> eventthread_ = nullptr;

    TimerId heartbeat_timer_ = 0;
    std::atomic<int64_t> last_server_reply_ms_;
    bool protocol_error_ = false;
    bool join_sent_ = false;
};
#endif // SIGCONNECTION_H
