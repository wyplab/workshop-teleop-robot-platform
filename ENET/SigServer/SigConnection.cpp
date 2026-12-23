#include "SigConnection.h"
#include "SigServer.h"
#include "ConnectionManager.h"
#include <algorithm>
#include <cstdio>
#include <memory>

SigConnection::SigConnection(TaskScheduler *scheduler, int socket, bool simHandoff)
    : TcpConnection(scheduler, socket)
    , sim_handoff_(simHandoff)
    , state_(NONE)
    , last_active_ms_(NowMillis())
    , teleop_armed_(false)
    , last_teleop_ms_(0)
{
    // 读回调：处理信令数据
    this->SetReadCallback([this](std::shared_ptr<TcpConnection>, BufferReader& buffer) {
        return this->OnRead(buffer);
    });

    // 关闭回调：连接断开时处理资源回收 / 断线保活
    this->SetCloseCallback([this](std::shared_ptr<TcpConnection>) {
        this->DisConnected();
    });
}

SigConnection::~SigConnection()
{
    Clear();
}

void SigConnection::MarkActive()
{
    last_active_ms_.store(NowMillis());
}

bool SigConnection::IsHeartbeatTimeout(int64_t now_ms, int64_t timeout_ms) const
{
    return (now_ms - last_active_ms_.load()) > timeout_ms;
}

bool SigConnection::IsTeleopTimeout(int64_t now_ms, int64_t timeout_ms) const
{
    if (sim_handoff_) {
        std::lock_guard<std::mutex> lock(motion_mutex_);
        return motion_.expired(now_ms, timeout_ms);
    }
    if(state_ != PULLER || !teleop_armed_.load())
    {
        return false;
    }
    return (now_ms - last_teleop_ms_.load()) > timeout_ms;
}

void SigConnection::ExpireSimMotion(int64_t checkedAt, bool force)
{
    std::shared_ptr<SigConnection> target;
    {
        std::lock_guard<std::mutex> lock(motion_mutex_);
        // The registry snapshot may predate a fresh grant. Recheck before
        // consuming a deadline and never let an old sweep revoke that grant.
        if (!force && !motion_.expired(checkedAt)) return;
        if (!motion_.disarm()) return;
        target = std::dynamic_pointer_cast<SigConnection>(conn_.lock());
        if (!target || !target->ReleaseController(code_)) return;
    }
    target->BeginSimStop(ESTOP_TIMEOUT);
}

void SigConnection::OnTeleopTimeout(int64_t checkedAt)
{
    if (sim_handoff_) { ExpireSimMotion(checkedAt, false); return; }
    OnTeleopTimeout();
}

void SigConnection::OnTeleopTimeout()
{
    if (sim_handoff_) { ExpireSimMotion(0, true); return; }
    bool expected = true;
    if(!teleop_armed_.compare_exchange_strong(expected, false))
    {
        return;
    }

    TcpConnection::Ptr peer = conn_.lock();
    auto target = std::dynamic_pointer_cast<SigConnection>(peer);
    if(target && !target->IsClosed() && target->ReleaseController(code_))
    {
        Estop_body estop;
        estop.state = ESTOP_TRIGGERED;
        estop.reason = ESTOP_TIMEOUT;
        if (target->sim_handoff_) { target->BeginSimStop(estop.reason); return; }
        target->Send(reinterpret_cast<const char*>(&estop), estop.len);
        printf("[Watchdog] 控制端指令超时 code=%s -> 向被控端 %s 注入 ESTOP_TIMEOUT\n",
               code_.c_str(), target->GetCode().c_str());
    }
}

bool SigConnection::TryClaimController(const std::string& pullerCode)
{
    if(pullerCode.empty())
    {
        return false;
    }

    // In guarded mode neither a zero-valued tick nor a recording request claims the seat.
    if (sim_handoff_) return IsController(pullerCode);
    std::string currentOwner;
    {
        std::lock_guard<std::mutex> lock(ctrl_mutex_);
        if(controller_code_.empty() || controller_code_ == pullerCode)
        {
            if(controller_code_.empty())
            {
                printf("[Arbitration] 控制端 %s 取得被控端 %s 控制权\n",
                       pullerCode.c_str(), code_.c_str());
            }
            controller_code_ = pullerCode;
            return true;
        }
        currentOwner = controller_code_;
    }

    // 锁外检查原持有者是否仍在线，避免与 ConnectionManager 交叉加锁
    TcpConnection::Ptr ownerConn = ConnectionManager::GetInstance()->QueryConn(currentOwner);
    if(!ownerConn || ownerConn->IsClosed())
    {
        std::lock_guard<std::mutex> lock(ctrl_mutex_);
        if(controller_code_ == currentOwner || controller_code_.empty())
        {
            printf("[Arbitration] 原控制端 %s 已离线，控制端 %s 接管被控端 %s\n",
                   currentOwner.c_str(), pullerCode.c_str(), code_.c_str());
            controller_code_ = pullerCode;
            return true;
        }
    }
    return false;
}

bool SigConnection::IsController(const std::string& pullerCode) const
{
    if(pullerCode.empty())
    {
        return false;
    }
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    return controller_code_ == pullerCode;
}

bool SigConnection::ReleaseController(const std::string& pullerCode)
{
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    if(!pullerCode.empty() && controller_code_ == pullerCode)
    {
        controller_code_.clear();
        return true;
    }
    return false;
}

void SigConnection::ClearController()
{
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    controller_code_.clear();
    handoff_.reset();
}

void SigConnection::BeginSimStop(uint8_t reason)
{
    if (!sim_handoff_ || state_ != PUSHER || IsClosed()) return;
    if (reason < ESTOP_OPERATOR || reason > ESTOP_VIDEO_LOST) reason = ESTOP_OPERATOR;
    SimStopFrame request;
    {
        std::lock_guard<std::mutex> lock(ctrl_mutex_);
        controller_code_.clear();
        request = handoff_.begin(reason, NowMillis());
    }
    // Ordinary STOP is still sent for peers that do not implement proof.
    // They cannot produce evidence and stay read-only in this mode.
    Estop_body stop;
    stop.reason = reason;
    Send(reinterpret_cast<const char*>(&stop), stop.len);
    Send(reinterpret_cast<const char*>(&request), request.len);
    printf("[SimStop] device=%s phase=pending epoch=%llu request=%llu\n", code_.c_str(),
           (unsigned long long)request.epoch, (unsigned long long)request.request);
}

void SigConnection::PollStopProof(int64_t now)
{
    if (!sim_handoff_ || state_ != PUSHER || IsClosed()) return;
    SimStopFrame out;
    {
        std::lock_guard<std::mutex> lock(ctrl_mutex_);
        if (!handoff_.poll(now, out)) return;
    }
    Send(reinterpret_cast<const char*>(&out), out.len);
}

void SigConnection::HandleSimProof(const packet_head* data)
{
    if (!sim_handoff_ || state_ != PUSHER || data->len != sizeof(SimStopFrame)) return;
    SimStopFrame in;
    std::memcpy(static_cast<void*>(&in), data, sizeof(in));
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    const auto now = NowMillis();
    const bool before = handoff_.ready(now);
    if (handoff_.accept(in, now) && (before != handoff_.ready(now) || in.phase == SimStopFrame::Ack))
        printf("[SimStop] device=%s request=%llu phase=%s\n", code_.c_str(),
               (unsigned long long)in.request, in.phase == SimStopFrame::Ack ? "ack" :
               (handoff_.ready(now) ? "sim-rest" : "pending"));
}

bool SigConnection::ClaimAfterStop(const std::string& code)
{
    if (!sim_handoff_) return TryClaimController(code);
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    if (state_ != PUSHER || code.empty() || !controller_code_.empty() ||
        !handoff_.consume(NowMillis())) return false;
    controller_code_ = code;
    printf("[SimStop] device=%s phase=granted owner=%s\n", code_.c_str(), code.c_str());
    return true;
}

void SigConnection::NotifyControllerLost()
{
    if(state_ != PULLER || code_.empty())
    {
        return;
    }
    if (sim_handoff_) {
        std::lock_guard<std::mutex> lock(motion_mutex_);
        motion_.disarm();
    }
    teleop_armed_.store(false);

    TcpConnection::Ptr peer = conn_.lock();
    auto target = std::dynamic_pointer_cast<SigConnection>(peer);
    if(target && !target->IsClosed() && target->ReleaseController(code_))
    {
        Estop_body estop;
        estop.state = ESTOP_TRIGGERED;
        estop.reason = ESTOP_CTRL_LOST;
        if (target->sim_handoff_) { target->BeginSimStop(estop.reason); return; }
        target->Send(reinterpret_cast<const char*>(&estop), estop.len);
        printf("[Safety] 控制端断线 code=%s -> 向被控端 %s 注入 ESTOP_CTRL_LOST\n",
               code_.c_str(), target->GetCode().c_str());
    }
}

// 连接关闭入口
void SigConnection::DisConnected()
{
    // 已注册且存在订阅关系时，先进入断线宽限期：
    // 1. 如果是持有控制权的拉流端，必须立刻向被控端注入 ESTOP_CTRL_LOST，不能等 30 秒宽限期！
    // 2. 必须从在线连接表移除，否则死连接会一直留在 connMaps_ 里反复触发心跳超时。
    if(!cleared_ && !code_.empty() && !objectes_.empty())
    {
        NotifyControllerLost();

        OfflineRecord record;
        record.peers = objectes_;
        record.streamAddress = streamAddres_;
        record.role = state_;
        ConnectionManager::GetInstance()->MarkOffline(code_, record);
        ConnectionManager::GetInstance()->RmvConn(code_);

        state_ = CLOSE;
        conn_.reset();
        objectes_.clear();
        ClearController();
        code_.clear();
        cleared_ = true;
        return;
    }

    Clear();
}

void SigConnection::AddCustom(const std::string &code)
{
    if(code.empty())
    {
        return;
    }
    for(const auto& item : objectes_)
    {
        if(item == code)
        {
            return;
        }
    }
    objectes_.push_back(code);
}

void SigConnection::RmoveCustom(const std::string &code)
{
    if (ReleaseController(code) && sim_handoff_) BeginSimStop(ESTOP_CTRL_LOST);

    if(objectes_.empty())
    {
        return;
    }

    objectes_.erase(std::remove(objectes_.begin(), objectes_.end(), code), objectes_.end());

    if(objectes_.empty() && state_ != CLOSE)
    {
        state_ = IDLE;
        conn_.reset();
        ClearController();
    }
}

void SigConnection::RestoreRelationship(const std::vector<std::string>& peers, RoleState role)
{
    for(const auto& peer : peers)
    {
        if(peer == code_)
        {
            continue;
        }

        TcpConnection::Ptr con = ConnectionManager::GetInstance()->QueryConn(peer);
        if(!con || con->IsClosed())
        {
            continue;
        }

        auto sigCon = std::dynamic_pointer_cast<SigConnection>(con);
        if(!sigCon)
        {
            continue;
        }

        // 双向恢复订阅关系
        AddCustom(peer);
        sigCon->AddCustom(code_);

        // 拉流端需要重新指回被控端，否则指令发不出去
        if(role == PULLER)
        {
            conn_ = con;
        }
        else if(sigCon->GetRoleState() == PULLER)
        {
            sigCon->conn_ = shared_from_this();
        }
    }

    // 确实恢复了至少一个在线对端，才恢复断线前的角色；否则保持 IDLE
    if(!objectes_.empty() && (role == PULLER || role == PUSHER))
    {
        state_ = role;
    }
}

void SigConnection::NotifyOffline(const std::string &offlineCode,
                                  const std::vector<std::string>& peers)
{
    DeleteStream_body body;

    for(const auto& peer : peers)
    {
        TcpConnection::Ptr con = ConnectionManager::GetInstance()->QueryConn(peer);
        if(!con)
        {
            continue;
        }

        auto ctrCon = std::dynamic_pointer_cast<SigConnection>(con);
        if(!ctrCon)
        {
            continue;
        }

        ctrCon->RmoveCustom(offlineCode);
        body.SetStreamCount(static_cast<int>(ctrCon->objectes_.size()));
        con->Send((const char*)&body, body.len);
    }
}

bool SigConnection::OnRead(BufferReader &buffer)
{
    MarkActive();

    // 只有"处理了一个完整包"才继续循环，半包就退出等下一次数据，
    // 否则缓冲区里残留的不完整数据会把这个线程卡死。
    while(buffer.ReadableBytes() >= sizeof(packet_head))
    {
        if(!HandleMessage(buffer))
        {
            break;
        }
    }

    // 协议错误（例如长度字段非法）时返回 false，由 TcpConnection 关闭连接
    return !protocol_error_;
}

bool SigConnection::HandleMessage(BufferReader &buffer)
{
    if(buffer.ReadableBytes() < sizeof(packet_head))
    {
        return false;
    }

    const packet_head* data = reinterpret_cast<const packet_head*>(buffer.Peek());

    // 长度必须至少能容下包头，否则是非法包；不能前进会导致死循环
    if(data->len < sizeof(packet_head))
    {
        printf("非法包长度 len=%u cmd=%u\n", data->len, data->cmd);
        protocol_error_ = true;
        return false;
    }

    // 半包，等下一次数据
    if(buffer.ReadableBytes() < data->len)
    {
        return false;
    }

    DispatchPacket(data);
    buffer.Retrieve(data->len);
    return true;
}

void SigConnection::DispatchPacket(const packet_head* data)
{
    switch(data->cmd)
    {
    case SIM_STOP:
        HandleSimProof(data);
        break;
    case JOIN:
        HandleJion(data);
        break;
    case OBTAINSTREAM:
        HandleObtainStream(data);
        break;
    case CREATESTREAM:
        HandleCreateStream(data);
        break;
    case DELETESTREAM:
        HandleDeleteStream(data);
        break;
    case HEARTBEAT:
        HandleHeartbeat(data);
        break;
    case ESTOP:
        HandleEstop(data);
        break;
    case ROBOTSTATE:
        HandleRobotState(data);
        break;
    case RECORD_CTRL:
        HandleRecordCtrl(data);
        break;
    case LIST_DEVICES:
        HandleListDevices();
        break;
    case MOUSE:
    case MOUSEMOVE:
    case KEY:
    case WHEEL:
    case VELOCITY:
    case GIMBAL:
        HandleOtherMessage(data);
        break;
    default:
        break;
    }
}

void SigConnection::Clear()
{
    if(cleared_)
    {
        return;
    }
    cleared_ = true;

    NotifyControllerLost();

    state_ = CLOSE;
    conn_.reset();
    ClearController();

    DeleteStream_body body;
    for(const auto& peer : objectes_)
    {
        TcpConnection::Ptr con = ConnectionManager::GetInstance()->QueryConn(peer);
        if(!con)
        {
            continue;
        }

        auto ctrCon = std::dynamic_pointer_cast<SigConnection>(con);
        if(!ctrCon)
        {
            continue;
        }

        ctrCon->RmoveCustom(code_);
        body.SetStreamCount(static_cast<int>(ctrCon->objectes_.size()));
        con->Send((const char*)&body, body.len);
    }
    objectes_.clear();

    if(!code_.empty())
    {
        ConnectionManager::GetInstance()->RmvConn(code_);
        code_.clear();
    }

    printf("con size: %u\n", ConnectionManager::GetInstance()->Size());
}

void SigConnection::HandleJion(const packet_head *data)
{
    JoinReply_body reply;
    if(data->len < sizeof(Join_body))
    {
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    const Join_body* body = reinterpret_cast<const Join_body*>(data);

    if(!this->IsNoJion())
    {
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    std::string code = body->GetId();
    if(code.empty())
    {
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    // 1. 断线宽限期内重连：恢复订阅关系与角色
    OfflineRecord record;
    if(ConnectionManager::GetInstance()->TakeOffline(code, record))
    {
        code_ = code;
        streamAddres_ = record.streamAddress;
        state_ = IDLE;
        ConnectionManager::GetInstance()->AddConn(code, shared_from_this());
        RestoreRelationship(record.peers, record.role);

        printf("重连恢复 code=%s role=%d peers=%zu\n",
               code.c_str(), static_cast<int>(state_), objectes_.size());
        reply.SetCode(SUCCESSFUL);
        this->Send((const char*)&reply, reply.len);
        if (sim_handoff_ && state_ == PUSHER) BeginSimStop(ESTOP_CTRL_LOST);
        return;
    }

    // 2. 正常注册：标识不能重复
    TcpConnection::Ptr ptr = ConnectionManager::GetInstance()->QueryConn(code);
    if(ptr)
    {
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    code_ = code;
    state_ = IDLE;
    ConnectionManager::GetInstance()->AddConn(code, shared_from_this());
    printf("Join code=%s count=%u\n", code.c_str(), ConnectionManager::GetInstance()->Size());

    reply.SetCode(SUCCESSFUL);
    this->Send((const char*)&reply, reply.len);
}

void SigConnection::HandleHeartbeat(const packet_head *data)
{
    if(data->len < sizeof(Heartbeat_body))
    {
        return;
    }
    const Heartbeat_body* body = reinterpret_cast<const Heartbeat_body*>(data);

    HeartbeatReply_body reply;
    reply.timestamp = body->timestamp;

    MarkActive();
    this->Send((const char*)&reply, reply.len);
}

void SigConnection::HandleObtainStream(const packet_head *data)
{
    if(data->len < sizeof(ObtainStream_body))
    {
        return;
    }
    DoObtainStream(reinterpret_cast<const ObtainStream_body*>(data));
}

void SigConnection::HandleCreateStream(const packet_head *data)
{
    if(data->len < sizeof(CreateStreamReply_body))
    {
        return;
    }
    DoCreateStream(reinterpret_cast<const CreateStreamReply_body*>(data));
}

void SigConnection::HandleDeleteStream(const packet_head *data)
{
    (void)data;
    if(this->IsBusy())
    {
        Clear();
    }
}

void SigConnection::HandleEstop(const packet_head *data)
{
    if(state_ != PULLER || data->len < sizeof(Estop_body))
    {
        return;
    }

    TcpConnection::Ptr peer = conn_.lock();
    auto target = std::dynamic_pointer_cast<SigConnection>(peer);
    if(!target || target->IsClosed())
    {
        return;
    }

    const Estop_body* estop = reinterpret_cast<const Estop_body*>(data);
    if(estop->state == ESTOP_TRIGGERED)
    {
        if (target->sim_handoff_) {
            target->BeginSimStop(estop->reason);
            return;
        }
        // 安全优先：任何已订阅的拉流端（包括观察者）都可以触发急停
        last_vel_seq_ = 0;
        last_gimbal_seq_ = 0;
        printf("[Safety] PULLER %s 触发急停 reason=%u -> %s\n",
               code_.c_str(), estop->reason, target->GetCode().c_str());
        target->Send(reinterpret_cast<const char*>(estop), estop->len);
    }
    else if (estop->state == ESTOP_RELEASED && estop->len == sizeof(Estop_body))
    {
        bool granted;
        if (target->sim_handoff_) {
            std::lock_guard<std::mutex> lock(motion_mutex_);
            granted = target->ClaimAfterStop(code_);
            if (granted) motion_.grant(NowMillis());
        } else {
            granted = target->ClaimAfterStop(code_);
        }
        if(!granted)
        {
            printf("[Arbitration] 观察者 %s 试图解除 %s 急停，已拒绝\n",
                   code_.c_str(), target->GetCode().c_str());
            return;
        }
        if (!target->sim_handoff_) {
            last_vel_seq_ = 0;
            last_gimbal_seq_ = 0;
        }
        printf("[Safety] PULLER %s 解除急停 -> %s\n",
               code_.c_str(), target->GetCode().c_str());
        target->Send(reinterpret_cast<const char*>(estop), estop->len);
    }
}

void SigConnection::HandleRobotState(const packet_head *data)
{
    if(state_ != PUSHER || data->len != sizeof(RobotState_body))
    {
        return;
    }

    RobotState_body state = *reinterpret_cast<const RobotState_body*>(data);
    if (sim_handoff_) {
        // Ordinary telemetry can invalidate proof but can never create it.
        const bool contradicts = state.estop != ESTOP_TRIGGERED ||
                                 state.linear != 0.0f || state.angular != 0.0f;
        bool restart;
        {
            std::lock_guard<std::mutex> lock(ctrl_mutex_);
            restart = (!controller_code_.empty() && state.estop != ESTOP_RELEASED) ||
                      (handoff_.acknowledged() && contradicts);
        }
        if (restart) BeginSimStop(state.reason);
    }
    std::vector<std::string> peers = objectes_;

    for(const auto& peer : peers)
    {
        TcpConnection::Ptr con = ConnectionManager::GetInstance()->QueryConn(peer);
        if(!con || con->IsClosed())
        {
            continue;
        }
        // 按接收方改写控制权标记：持权端显示 [控制权]，其余拉流端显示 [观察模式]
        state.is_controller = IsController(peer) ? 1 : 0;
        con->Send(reinterpret_cast<const char*>(&state), state.len);
    }
}

void SigConnection::HandleRecordCtrl(const packet_head *data)
{
    if(data->len < sizeof(RecordCtrl_body))
    {
        return;
    }

    const RecordCtrl_body* req = reinterpret_cast<const RecordCtrl_body*>(data);

    if(state_ == PULLER)
    {
        TcpConnection::Ptr peer = conn_.lock();
        auto target = std::dynamic_pointer_cast<SigConnection>(peer);
        if(!target || target->IsClosed())
        {
            return;
        }
        if(!target->TryClaimController(code_))
        {
            RecordCtrl_body deny;
            deny.action = RECORD_STATUS;
            deny.result = 1;
            deny.recording = 0;
            deny.seq = req->seq;
            deny.timestamp = static_cast<uint64_t>(NowMillis());
            deny.SetTag(req->GetTag());
            deny.SetDetail("denied: observer mode");
            this->Send(reinterpret_cast<const char*>(&deny), deny.len);
            return;
        }
        printf("[Record] PULLER %s -> PUSHER %s action=%u tag=%s\n",
               code_.c_str(), target->GetCode().c_str(), req->action, req->GetTag().c_str());
        target->Send(reinterpret_cast<const char*>(req), req->len);
    }
    else if(state_ == PUSHER)
    {
        std::vector<std::string> peers = objectes_;
        for(const auto& peer : peers)
        {
            TcpConnection::Ptr con = ConnectionManager::GetInstance()->QueryConn(peer);
            if(!con || con->IsClosed())
            {
                continue;
            }
            con->Send(reinterpret_cast<const char*>(req), req->len);
        }
    }
}

void SigConnection::HandleListDevices()
{
    std::vector<std::string> online;
    ConnectionManager::GetInstance()->ForEach(
        [&](const std::string& code, const TcpConnection::Ptr& con) {
            if(!con || con->IsClosed() || code.empty() || code == code_)
            {
                return;
            }
            auto sigCon = std::dynamic_pointer_cast<SigConnection>(con);
            if(!sigCon || !sigCon->IsAlive())
            {
                return;
            }
            // 返回所有可被控制的在线节点（IDLE / PUSHER），过滤掉纯拉流端（PULLER）
            if(sigCon->GetRoleState() != PULLER)
            {
                online.push_back(code);
            }
        });

    std::sort(online.begin(), online.end());

    std::string joined;
    for(size_t i = 0; i < online.size(); ++i)
    {
        if(i > 0) joined.push_back(',');
        joined += online[i];
    }

    DeviceList_body reply;
    reply.count = static_cast<uint16_t>(online.size());
    reply.SetDevices(joined);
    this->Send(reinterpret_cast<const char*>(&reply), reply.len);
}

void SigConnection::HandleSimMotion(const packet_head* data,
                                    const std::shared_ptr<SigConnection>& target)
{
    using Window = SimCommandWindow;
    Window::Channel channel;
    uint32_t seq;
    if (data->cmd == VELOCITY && data->len == sizeof(Velocity_body)) {
        const auto* v = reinterpret_cast<const Velocity_body*>(data);
        if (!std::isfinite(v->linear) || !std::isfinite(v->angular)) return;
        channel = Window::Channel::Velocity;
        seq = v->seq;
    } else if (data->cmd == GIMBAL && data->len == sizeof(Gimbal_body)) {
        const auto* g = reinterpret_cast<const Gimbal_body*>(data);
        if (!std::isfinite(g->pan) || !std::isfinite(g->tilt)) return;
        channel = Window::Channel::Gimbal;
        seq = g->seq;
    } else {
        return;
    }

    bool stop = false;
    {
        std::lock_guard<std::mutex> lock(motion_mutex_);
        if (!target->IsController(code_)) return;
        const auto result = motion_.receive(channel, seq, NowMillis());
        if (result == Window::Result::Rejected) return;
        if (result == Window::Result::TimedOut) {
            motion_.disarm();
            if (!target->ReleaseController(code_)) return;
            stop = true;
        }
    }
    if (stop) target->BeginSimStop(ESTOP_TIMEOUT);
    else target->Send(reinterpret_cast<const char*>(data), data->len);
}

void SigConnection::HandleOtherMessage(const packet_head *data)
{
    // 只有拉流端（控制端）的指令才需要转发给被控端
    if(state_ != PULLER)
    {
        return;
    }

    TcpConnection::Ptr peer = conn_.lock();
    auto target = std::dynamic_pointer_cast<SigConnection>(peer);
    if(!target || target->IsClosed())
    {
        return;
    }

    if (target->sim_handoff_) {
        HandleSimMotion(data, target);
        return;
    }

    // 遥操作运动指令：单控制权仲裁 + 按类型序号去重 + 喂服务端看门狗
    if(data->cmd == VELOCITY)
    {
        if(data->len < sizeof(Velocity_body))
        {
            return;
        }
        if(!target->TryClaimController(code_))
        {
            return;
        }
        const Velocity_body* velocity = reinterpret_cast<const Velocity_body*>(data);
        if(velocity->seq != 0 && velocity->seq <= last_vel_seq_)
        {
            return;
        }
        last_vel_seq_ = velocity->seq;
        last_teleop_ms_.store(NowMillis());
        teleop_armed_.store(true);
    }
    else if(data->cmd == GIMBAL)
    {
        if(data->len < sizeof(Gimbal_body))
        {
            return;
        }
        if(!target->TryClaimController(code_))
        {
            return;
        }
        const Gimbal_body* gimbal = reinterpret_cast<const Gimbal_body*>(data);
        if(gimbal->seq != 0 && gimbal->seq <= last_gimbal_seq_)
        {
            return;
        }
        last_gimbal_seq_ = gimbal->seq;
        last_teleop_ms_.store(NowMillis());
        teleop_armed_.store(true);
    }

    target->Send(reinterpret_cast<const char*>(data), data->len);
}

// 拉流：控制端请求观看某个被控端的画面
void SigConnection::DoObtainStream(const packet_head *data)
{
    ObtainStreamReply_body reply;
    CreateStream_body create_request;

    const ObtainStream_body* body = reinterpret_cast<const ObtainStream_body*>(data);
    std::string code = body->GetId();

    // 1. 目标必须存在
    TcpConnection::Ptr conn = ConnectionManager::GetInstance()->QueryConn(code);
    if(!conn)
    {
        printf("远程目标不存在: %s\n", code.c_str());
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    // 2. 不能拉自己的流
    if(conn == shared_from_this())
    {
        printf("不能控制自己\n");
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    auto target = std::dynamic_pointer_cast<SigConnection>(conn);
    if(!target)
    {
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    // 3. 自身必须空闲；或者断线宽限期重连恢复后重新向同一个目标请求播放地址
    const bool alreadySubscribedSame = (state_ == PULLER && conn_.lock() == conn);
    if(!this->IsIdle() && !alreadySubscribedSame)
    {
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        return;
    }

    switch(target->GetRoleState())
    {
    case IDLE:
    {
        // 目标空闲：通知它开始推流，并下发建议推流地址
        printf("目标空闲: %s\n", code.c_str());
        state_ = PULLER;
        AddCustom(code);
        target->AddCustom(code_);
        conn_ = conn;

        std::string rtmpBase = SigServer::GetRtmpBaseUrl();
        if(!rtmpBase.empty())
        {
            create_request.SetstreamAddres(rtmpBase + "/" + target->GetCode());
        }

        reply.SetCode(SUCCESSFUL);
        target->Send((const char*)&create_request, create_request.len);
        this->Send((const char*)&reply, reply.len);
        break;
    }

    case NONE:
        printf("目标没上线\n");
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        break;

    case CLOSE:
        printf("目标离线\n");
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        break;

    case PULLER:
        printf("目标忙碌\n");
        reply.SetCode(SERVER_ERROR);
        this->Send((const char*)&reply, reply.len);
        break;

    case PUSHER:
        if(target->GetStreamAddres().empty())
        {
            printf("目标正在推流，但是流地址异常\n");
            reply.SetCode(SERVER_ERROR);
            this->Send((const char*)&reply, reply.len);
        }
        else
        {
            // 流已存在，直接回播放地址
            printf("目标正在推流: %s -> %s\n", code.c_str(), target->GetStreamAddres().c_str());
            state_ = PULLER;
            AddCustom(code);
            target->AddCustom(code_);
            conn_ = conn;

            PlayStream_body play;
            play.SetCode(SUCCESSFUL);
            play.SetstreamAddres(target->GetStreamAddres());
            this->Send((const char*)&play, play.len);
        }
        break;

    default:
        break;
    }
}

// 被控端创建流后回报流地址，分发给所有关联的拉流端
void SigConnection::DoCreateStream(const packet_head *data)
{
    const CreateStreamReply_body* reply =
        reinterpret_cast<const CreateStreamReply_body*>(data);

    streamAddres_ = (sim_handoff_ && reply->result != SUCCESSFUL)
                      ? std::string() : reply->GetstreamAddres();
    printf("stream addr: %s\n", streamAddres_.c_str());

    // 拷贝一份再遍历：回调里可能 RmoveCustom 修改 objectes_
    std::vector<std::string> peers = objectes_;
    PlayStream_body body;

    for(const auto& peer : peers)
    {
        TcpConnection::Ptr conn = ConnectionManager::GetInstance()->QueryConn(peer);
        if(!conn)
        {
            RmoveCustom(peer);
            continue;
        }

        auto target = std::dynamic_pointer_cast<SigConnection>(conn);
        if(!target)
        {
            continue;
        }

        if(streamAddres_.empty())
        {
            printf("流地址异常\n");
            body.SetCode(SERVER_ERROR);
            target->Send((const char*)&body, body.len);
            continue;
        }

        switch(target->GetRoleState())
        {
        case NONE:
        case IDLE:
        case CLOSE:
        case PUSHER:
            body.SetCode(SERVER_ERROR);
            RmoveCustom(peer);
            target->Send((const char*)&body, body.len);
            break;

        case PULLER:
            // 进入推流态，把播放地址发给拉流端
            if (state_ != PUSHER) {
                state_ = PUSHER;
                if (sim_handoff_) BeginSimStop(ESTOP_OPERATOR);
            }
            body.SetCode(SUCCESSFUL);
            body.SetstreamAddres(streamAddres_);
            target->Send((const char*)&body, body.len);
            break;

        default:
            break;
        }
    }
}
