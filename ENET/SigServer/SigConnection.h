#ifndef _SIGCONNECTION_H_
#define _SIGCONNECTION_H_
#include <map>
#include <vector>
#include <string>
#include <cstdint>
#include <memory>
#include <atomic>
#include <mutex>
#include "define.h"
#include "SimHandoff.h"
#include "SimCommandWindow.h"
#include "../EdoyunNet/TcpConnection.h"

class SigConnection : public TcpConnection
{
public:
    SigConnection(TaskScheduler* scheduler, int socket, bool simHandoff = false);
    ~SigConnection();

public:
    // 状态判断 + 属性操作
    bool IsAlive() const   { return state_ != CLOSE; }
    bool IsNoJion() const  { return state_ == NONE; }
    bool IsIdle() const    { return state_ == IDLE; }
    bool IsBusy() const    { return state_ == PULLER || state_ == PUSHER; }

    void DisConnected();

    void AddCustom(const std::string& code);
    void RmoveCustom(const std::string& code);

    RoleState GetRoleState() const { return state_; }
    std::string GetCode() const { return code_; }
    std::string GetStreamAddres() const { return streamAddres_; }

    // 心跳
    void MarkActive();
    int64_t LastActiveTime() const { return last_active_ms_.load(); }
    // 返回 true 表示已超时，需要断开
    bool IsHeartbeatTimeout(int64_t now_ms, int64_t timeout_ms) const;

    // 遥操作服务端看门狗（运行在 PULLER 连接上）
    bool IsTeleopTimeout(int64_t now_ms, int64_t timeout_ms) const;
    void OnTeleopTimeout();
    void OnTeleopTimeout(int64_t checkedAt);
    void PollStopProof(int64_t now);

    // 单控制权仲裁（运行在 PUSHER / 机器人连接上）
    bool TryClaimController(const std::string& pullerCode);
    bool IsController(const std::string& pullerCode) const;
    bool ReleaseController(const std::string& pullerCode);
    void ClearController();

    // 重连恢复：把断线前保存的订阅关系接回来
    void RestoreRelationship(const std::vector<std::string>& peers, RoleState role);

    // 通知订阅方"该设备已离线"（供过期清理时调用）
    static void NotifyOffline(const std::string& offlineCode,
                              const std::vector<std::string>& peers);

    std::vector<std::string> GetCustoms() const { return objectes_; }

protected:
    bool OnRead(BufferReader& buffer);
    bool HandleMessage(BufferReader& buffer);
    void DispatchPacket(const packet_head* data);
    void Clear();

private:
    void HandleJion(const packet_head* data);
    void HandleHeartbeat(const packet_head* data);
    void HandleObtainStream(const packet_head* data);
    void HandleCreateStream(const packet_head* data);
    void HandleDeleteStream(const packet_head* data);
    void HandleOtherMessage(const packet_head* data);
    void HandleEstop(const packet_head* data);
    void HandleRobotState(const packet_head* data);
    void HandleRecordCtrl(const packet_head* data);
    void HandleListDevices();
    void DoObtainStream(const packet_head* data);
    void DoCreateStream(const packet_head* data);

    // 控制端失联时向被控端注入 ESTOP_CTRL_LOST 并释放控制权
    void NotifyControllerLost();
    void BeginSimStop(uint8_t reason);
    bool ClaimAfterStop(const std::string& code);
    void HandleSimProof(const packet_head* data);
    void HandleSimMotion(const packet_head* data, const std::shared_ptr<SigConnection>& target);
    void ExpireSimMotion(int64_t checkedAt, bool force);
    // Lock order: puller motion_mutex_ -> publisher ctrl_mutex_. No I/O under either.
    mutable std::mutex motion_mutex_;
    SimCommandWindow motion_;
    const bool sim_handoff_;
    SimHandoff handoff_;

private:
    RoleState state_;
    bool cleared_ = false;
    bool protocol_error_ = false;
    std::atomic<int64_t> last_active_ms_;

    // 遥操作看门狗：首次收到有效运动指令后上膛，超时后触发急停并解除上膛
    std::atomic<bool> teleop_armed_;
    std::atomic<int64_t> last_teleop_ms_;

    std::string code_;
    std::string streamAddres_;
    std::weak_ptr<TcpConnection> conn_;   // 关联的对端连接，不持有强引用，避免互相吊住
    std::vector<std::string> objectes_;   // 关联的客户端标识列表

    // 按指令类型分开记录最近序号，避免 VELOCITY / GIMBAL 互相误伤
    uint32_t last_vel_seq_ = 0;
    uint32_t last_gimbal_seq_ = 0;

    // 仅 PUSHER 使用：当前持有控制权的 PULLER code（空表示无人持有）
    mutable std::mutex ctrl_mutex_;
    std::string controller_code_;
};
#endif
