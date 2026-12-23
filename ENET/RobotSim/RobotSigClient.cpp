#include "RobotSigClient.h"
#include "SimStopResponder.h"
#include "../EdoyunNet/TcpSocket.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>

// 机器人侧信令连接封装（跑在 EdoyunNet 的 EventLoop 线程中）
class RobotSigConnection : public TcpConnection
{
public:
    RobotSigConnection(TaskScheduler* scheduler, int sockfd, RobotSigClient* owner)
        : TcpConnection(scheduler, sockfd)
        , owner_(owner)
    {
        this->SetReadCallback([this](std::shared_ptr<TcpConnection>, BufferReader& buf) {
            return this->OnRead(buf);
        });
        this->SetCloseCallback([this](std::shared_ptr<TcpConnection>) {
            this->OnClose();
        });
    }

    ~RobotSigConnection() override
    {
        StopHeartbeat();
    }

    void ReportSimStep()
    {
        SimStopFrame sample;
        if (proof_.afterStep(owner_->robot_, owner_->safety_, sample))
            Send(reinterpret_cast<const char*>(&sample), sample.len);
    }

    void SendJoin(const std::string& code)
    {
        Join_body body;
        body.SetId(code);
        this->Send(reinterpret_cast<const char*>(&body), body.len);
    }

    void StartHeartbeat()
    {
        if(hb_timer_ != 0 || !task_schduler_)
        {
            return;
        }
        std::weak_ptr<RobotSigConnection> weak =
            std::static_pointer_cast<RobotSigConnection>(shared_from_this());
        hb_timer_ = task_schduler_->AddTimer([weak]() -> bool {
            auto self = weak.lock();
            if(!self || self->IsClosed())
            {
                return false;
            }
            Heartbeat_body hb;
            hb.timestamp = static_cast<uint64_t>(NowMillis());
            self->Send(reinterpret_cast<const char*>(&hb), hb.len);
            return true;
        }, 5000);
    }

    void StopHeartbeat()
    {
        if(hb_timer_ != 0 && task_schduler_)
        {
            task_schduler_->RemoveTimer(hb_timer_);
        }
        hb_timer_ = 0;
    }

private:
    bool OnRead(BufferReader& buffer)
    {
        while(buffer.ReadableBytes() >= sizeof(packet_head))
        {
            const packet_head* head = reinterpret_cast<const packet_head*>(buffer.Peek());
            if(head->len < sizeof(packet_head))
            {
                printf("[RobotSig] 非法包长度 len=%u cmd=%u\n", head->len, head->cmd);
                return false;
            }
            if(buffer.ReadableBytes() < head->len)
            {
                break;
            }

            // A connected socket is not a registered session. Reject malformed
            // replies and stop parsing this buffer immediately after a failed JOIN.
            // Returning false uses TcpConnection::Close and the existing retry loop.
            if (head->cmd == JOIN && head->len != sizeof(JoinReply_body)) return false;
            if (head->cmd != JOIN && !owner_->IsRegistered()) return false;
            Dispatch(head);
            if (head->cmd == JOIN && !owner_->IsRegistered()) return false;
            buffer.Retrieve(head->len);
        }
        return true;
    }

    void Dispatch(const packet_head* head)
    {
        if(!owner_)
        {
            return;
        }
        switch(head->cmd)
        {
        case SIM_STOP:
        {
            // Never substitute a model reading for a ROS or external driver.
            if (head->len != sizeof(SimStopFrame)) break;
            SimStopFrame in, ack;
            std::memcpy(static_cast<void*>(&in), head, sizeof(in));
            const bool simulated = !owner_->cfg_.publish_motion && !owner_->cfg_.camera_frame;
            if (proof_.receive(in, owner_->safety_, owner_->robot_, simulated, ack))
                Send(reinterpret_cast<const char*>(&ack), ack.len);
            break;
        }
        case JOIN:
            if(head->len >= sizeof(JoinReply_body))
            {
                const auto* r = reinterpret_cast<const JoinReply_body*>(head);
                if(r->result == SUCCESSFUL)
                {
                    StartHeartbeat();
                }
                owner_->OnJoinReply(r->result);
            }
            break;
        case CREATESTREAM:
        {
            std::string suggested;
            if(head->len >= sizeof(CreateStream_body))
            {
                const auto* req = reinterpret_cast<const CreateStream_body*>(head);
                suggested = req->GetstreamAddres();
            }
            owner_->OnCreateStream(suggested);
            break;
        }
        case DELETESTREAM:
            if(head->len >= sizeof(DeleteStream_body))
            {
                const auto* del = reinterpret_cast<const DeleteStream_body*>(head);
                owner_->OnDeleteStream(del->streamCount);
            }
            break;
        case VELOCITY:
            if(head->len >= sizeof(Velocity_body))
            {
                owner_->OnVelocity(*reinterpret_cast<const Velocity_body*>(head));
            }
            break;
        case GIMBAL:
            if(head->len >= sizeof(Gimbal_body))
            {
                owner_->OnGimbal(*reinterpret_cast<const Gimbal_body*>(head));
            }
            break;
        case ESTOP:
            if(head->len >= sizeof(Estop_body))
            {
                owner_->OnEstop(*reinterpret_cast<const Estop_body*>(head));
            }
            break;
        case RECORD_CTRL:
            if(head->len >= sizeof(RecordCtrl_body))
            {
                owner_->OnRecordCtrl(*reinterpret_cast<const RecordCtrl_body*>(head));
            }
            break;
        case HEARTBEAT:
            break;
        default:
            break;
        }
    }

    void OnClose()
    {
        StopHeartbeat();
        if(owner_)
        {
            owner_->OnDisconnected();
        }
    }

    SimStopResponder proof_;
    RobotSigClient* owner_;
    TimerId hb_timer_ = 0;
};

namespace
{
    TeleopSafety::Limits MakeLimits(int64_t timeoutMs)
    {
        TeleopSafety::Limits l;
        l.cmd_timeout_ms = timeoutMs;
        return l;
    }
}

RobotSigClient::RobotSigClient(const Config& cfg)
    : cfg_(cfg)
    , loop_(1)
    , safety_(MakeLimits(cfg.cmd_timeout_ms))
    , world_(cfg.camera_frame ? nullptr : std::make_shared<WorkshopWorld>())
    , robot_(world_, cfg.code)
{
    camera_.reset(new RobotCameraPusher(640, 360, 25, [this]() {
        return this->robot_.GetSnapshot();
    }, cfg.camera_frame, world_));
}

RobotSigClient::~RobotSigClient()
{
    Stop();
}

const char* RobotSigClient::ReasonName(uint8_t reason)
{
    switch(reason)
    {
    case ESTOP_NONE:       return "NONE";
    case ESTOP_OPERATOR:   return "OPERATOR";
    case ESTOP_CTRL_LOST:  return "CTRL_LOST";
    case ESTOP_TIMEOUT:    return "TIMEOUT";
    case ESTOP_VIDEO_LOST: return "VIDEO_LOST";
    default:               return "UNKNOWN";
    }
}

void RobotSigClient::Start()
{
    loop_.Loop();
    stop_.store(false);
    control_thread_.reset(new std::thread(&RobotSigClient::ControlLoop, this));
    connect_thread_.reset(new std::thread(&RobotSigClient::ConnectLoop, this));
}

void RobotSigClient::Stop()
{
    stop_.store(true);

    if(connect_thread_ && connect_thread_->joinable())
    {
        connect_thread_->join();
    }
    connect_thread_.reset();

    if(control_thread_ && control_thread_->joinable())
    {
        control_thread_->join();
    }
    control_thread_.reset();

    std::shared_ptr<RobotSigConnection> c;
    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        c = conn_;
        conn_.reset();
    }
    // 先等信令回调退出，再释放其连接和推流线程。连接析构前保留调度器。
    auto scheduler = loop_.GetTaskSchduler();
    loop_.Quit();
    if (c && !c->IsClosed()) c->DisConnect();
    c.reset();
    registered_.store(false);
    if (camera_) camera_->Stop();
}

void RobotSigClient::ConnectLoop()
{
    while(!stop_.load())
    {
        bool needConnect = false;
        {
            std::lock_guard<std::mutex> lock(conn_mutex_);
            // OnDisconnected clears conn_ after cleaning up the old session.
            // Do not install a new connection while that callback is still pending.
            needConnect = !conn_;
        }

        if(needConnect)
        {
            int fd = ConnectTcp(cfg_.sig_ip, cfg_.sig_port);
            if(fd >= 0)
            {
                auto conn = std::make_shared<RobotSigConnection>(
                    loop_.GetTaskSchduler().get(), fd, this);
                OnConnected(conn);
                conn->StartReading();
                conn->SendJoin(cfg_.code);
            }
            else
            {
                printf("[Robot %s] 连接信令服务器 %s:%u 失败，2 秒后重试\n",
                       cfg_.code.c_str(), cfg_.sig_ip.c_str(), cfg_.sig_port);
            }
        }

        for(int i = 0; i < 20 && !stop_.load(); ++i)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

void RobotSigClient::OnConnected(std::shared_ptr<RobotSigConnection> conn)
{
    std::lock_guard<std::mutex> lock(conn_mutex_);
    conn_ = std::move(conn);
    registered_.store(false);
    printf("[Robot %s] 已连接信令服务器 %s:%u，发送 JOIN\n",
           cfg_.code.c_str(), cfg_.sig_ip.c_str(), cfg_.sig_port);
}

void RobotSigClient::OnDisconnected()
{
    registered_.store(false);
    // 信令链路断开：立刻本地急停，保障现场安全
    safety_.StopAndLatch(ESTOP_CTRL_LOST);
    printf("[Robot %s] 信令连接断开 -> 本地触发 ESTOP_CTRL_LOST\n", cfg_.code.c_str());

    std::lock_guard<std::mutex> lock(conn_mutex_);
    conn_.reset();
}

void RobotSigClient::OnJoinReply(ResultCode result)
{
    if(result == SUCCESSFUL)
    {
        registered_.store(true);
        printf("[Robot %s] JOIN 成功，等待控制端连接\n", cfg_.code.c_str());
    }
    else
    {
        registered_.store(false);
        ++rejected_joins_;
        printf("[Robot %s] JOIN 失败 result=%d\n", cfg_.code.c_str(), static_cast<int>(result));
    }
}

void RobotSigClient::OnCreateStream(const std::string& suggestedUrl)
{
    std::string url = suggestedUrl;
    if(url.empty())
    {
        std::string base = cfg_.rtmp_base;
        while(!base.empty() && base.back() == '/') base.pop_back();
        url = base + "/" + cfg_.code;
    }

    bool ok = true;
    if(!cfg_.no_video && camera_)
    {
        ok = camera_->Start(url);
    }

    CreateStreamReply_body reply;
    if(ok)
    {
        streaming_.store(true);
        stream_start_ms_.store(NowMillis());
        video_lost_latched_.store(false);
        reply.SetCode(SUCCESSFUL);
        reply.SetstreamAddres(url);
        printf("[Robot %s] CREATESTREAM 响应成功 url=%s (video=%s)\n",
               cfg_.code.c_str(), url.c_str(), cfg_.no_video ? "OFF" : "ON");
    }
    else
    {
        reply.SetCode(SERVER_ERROR);
        printf("[Robot %s] CREATESTREAM 推流启动失败\n", cfg_.code.c_str());
    }

    std::shared_ptr<RobotSigConnection> c;
    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        c = conn_;
    }
    if(c && !c->IsClosed())
    {
        c->Send(reinterpret_cast<const char*>(&reply), reply.len);
    }
}

void RobotSigClient::OnDeleteStream(int remainPullers)
{
    printf("[Robot %s] 收到 DELETESTREAM remain=%d\n", cfg_.code.c_str(), remainPullers);
    if(remainPullers <= 0)
    {
        streaming_.store(false);
        if(camera_)
        {
            camera_->Stop();
        }
        // 所有观看/控制端已彻底离线，保持安全急停
        safety_.StopAndLatch(ESTOP_CTRL_LOST);
    }
}

void RobotSigClient::OnVelocity(const Velocity_body& body)
{
    safety_.OnVelocity(body.seq, body.timestamp, body.linear, body.angular, NowMillis());
}

void RobotSigClient::OnGimbal(const Gimbal_body& body)
{
    safety_.OnGimbal(body.seq, body.timestamp, body.pan, body.tilt, NowMillis());
}

void RobotSigClient::OnEstop(const Estop_body& body)
{
    if (cfg_.publish_motion && body.state == ESTOP_RELEASED &&
        (!streaming_.load() || camera_->IsStreamLost() || camera_->LastFrameSentMs() == 0 ||
         NowMillis() - camera_->LastFrameSentMs() > cfg_.video_timeout_ms))
        return;
    if (body.state == ESTOP_RELEASED) video_lost_latched_.store(false);
    safety_.OnEstop(body.state, body.reason, NowMillis());
    printf("[Robot %s] 收到 ESTOP state=%u(%s) reason=%u(%s)\n",
           cfg_.code.c_str(),
           body.state, body.state == ESTOP_TRIGGERED ? "TRIGGERED" : "RELEASED",
           body.reason, ReasonName(body.reason));
}

void RobotSigClient::OnRecordCtrl(const RecordCtrl_body& body)
{
    RecordCtrl_body ack;
    ack.action = RECORD_STATUS;
    ack.seq = body.seq;
    ack.timestamp = static_cast<uint64_t>(NowMillis());
    ack.SetTag(body.GetTag());

    if(!camera_ || cfg_.no_video)
    {
        ack.result = 1;
        ack.recording = 0;
        ack.SetDetail("no video camera active");
    }
    else if(body.action == RECORD_START)
    {
        const std::string ts = RecordTimestamp(cfg_.record_dir);

        std::string safeTag;
        std::string rawTag = body.GetTag();
        for(size_t i = 0; i < rawTag.size(); ++i)
        {
            char c = rawTag[i];
            if((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '-' || c == '_')
            {
                safeTag.push_back(c);
            }
        }
        std::string baseName = cfg_.code + "_" + (safeTag.empty() ? ts : (safeTag + "_" + ts)) + ".flv";
        std::string fullPath = cfg_.record_dir + "/" + baseName;

        bool ok = camera_->StartLocalRecord(fullPath);
        ack.result = ok ? 0 : 1;
        ack.recording = ok ? 1 : 0;
        ack.SetDetail(ok ? baseName : "start record failed");
        printf("[Robot %s] 收到 RECORD_CTRL START -> %s (%s)\n",
               cfg_.code.c_str(), fullPath.c_str(), ok ? "OK" : "FAIL");
    }
    else if(body.action == RECORD_STOP)
    {
        std::string prev = camera_->LocalRecordPath();
        uint64_t frames = camera_->LocalRecordFrames();
        camera_->StopLocalRecord();
        ack.result = 0;
        ack.recording = 0;
        size_t pos = prev.find_last_of("/\\");
        std::string base = (pos == std::string::npos) ? prev : prev.substr(pos + 1);
        char info[64] = {0};
        std::snprintf(info, sizeof(info), "%s (%llu frames)", base.c_str(), static_cast<unsigned long long>(frames));
        ack.SetDetail(info);
        printf("[Robot %s] 收到 RECORD_CTRL STOP -> %s\n", cfg_.code.c_str(), info);
    }
    else
    {
        ack.result = 0;
        ack.recording = camera_->IsLocalRecording() ? 1 : 0;
        ack.SetDetail(camera_->IsLocalRecording() ? "recording" : "idle");
    }

    std::shared_ptr<RobotSigConnection> c;
    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        c = conn_;
    }
    if(c && !c->IsClosed())
    {
        c->Send(reinterpret_cast<const char*>(&ack), ack.len);
    }
}

void RobotSigClient::SendTelemetry()
{
    std::shared_ptr<RobotSigConnection> c;
    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        c = conn_;
    }
    if(!c || c->IsClosed() || !registered_.load() || !streaming_.load())
    {
        return;
    }

    TeleopSafety::Output safe = safety_.GetOutput();
    SimRobot::Snapshot snap = robot_.GetSnapshot();
    int64_t now = NowMillis();

    RobotState_body st;
    st.last_seq = safe.last_seq;
    st.last_cmd_ts = safe.last_cmd_ts;
    st.cmd_age_ms = (safe.last_cmd_rx_ms > 0 && now >= safe.last_cmd_rx_ms)
                        ? static_cast<uint32_t>(now - safe.last_cmd_rx_ms)
                        : 0;
    st.estop = safe.estop ? ESTOP_TRIGGERED : ESTOP_RELEASED;
    st.reason = safe.reason;
    st.is_controller = 0; // 由服务端按接收方填写
    st.linear = snap.linear;
    st.angular = snap.angular;
    st.pan = snap.pan_deg;
    st.tilt = snap.tilt_deg;

    c->Send(reinterpret_cast<const char*>(&st), st.len);
}

void RobotSigClient::ControlLoop()
{
    const auto period = std::chrono::milliseconds(20); // 50Hz
    auto nextTick = std::chrono::steady_clock::now();
    uint64_t tick = 0;
    uint64_t lastFrames = 0;

    while(!stop_.load())
    {
        nextTick += period;
        int64_t nowMs = NowMillis();

        if(safety_.CheckWatchdog(nowMs))
        {
            printf("[RobotWatchdog %s] 超过 %lldms 未收到新指令 -> 速度清零 + 云台锁定 (ESTOP_TIMEOUT)\n",
                   cfg_.code.c_str(), static_cast<long long>(cfg_.cmd_timeout_ms));
        }

        // 测试用：在指定推流时长后模拟视频流中断
        if(cfg_.drop_video_after_ms > 0 && streaming_.load() && !cfg_.no_video && camera_)
        {
            int64_t startMs = stream_start_ms_.load();
            if(startMs > 0 && (nowMs - startMs) >= cfg_.drop_video_after_ms && !camera_->IsStreamLost())
            {
                camera_->SimulateStreamDrop(true);
            }
        }

        const int64_t lastVideoMs = camera_->LastFrameSentMs();
        const bool freshVideo = lastVideoMs > 0 && nowMs - lastVideoMs <= cfg_.video_timeout_ms;
        const bool cameraStalled = cfg_.camera_frame && !freshVideo &&
            nowMs - stream_start_ms_.load() > cfg_.video_timeout_ms;

        // 视频断流保护：推流中断时立刻输出零速并锁定云台（ESTOP_VIDEO_LOST）
        if(streaming_.load() && !cfg_.no_video && camera_ && (camera_->IsStreamLost() || cameraStalled))
        {
            bool expected = false;
            if(video_lost_latched_.compare_exchange_strong(expected, true))
            {
                safety_.StopAndLatch(ESTOP_VIDEO_LOST);
                printf("[RobotSafety %s] 视频推流中断 -> 速度清零 + 云台锁定 (ESTOP_VIDEO_LOST)\n",
                       cfg_.code.c_str());
            }
        }

        TeleopSafety::Output out = safety_.GetOutput();
        if (cfg_.publish_motion)
        {
            if (!registered_.load() || !streaming_.load() || !freshVideo || camera_->IsStreamLost())
            {
                out.linear = out.angular = out.pan_rate = out.tilt_rate = 0.0f;
            }
            cfg_.publish_motion(out);
        }
        robot_.Step(0.02f, out.linear, out.angular, out.pan_rate, out.tilt_rate,
                    out.estop, out.reason);

        if (!cfg_.publish_motion && !cfg_.camera_frame && registered_.load())
        {
            std::shared_ptr<RobotSigConnection> current;
            {
                std::lock_guard<std::mutex> lock(conn_mutex_);
                current = conn_;
            }
            if (current) current->ReportSimStep();
        }

        // 10Hz 回传机器人遥测
        if((tick % 5) == 0)
        {
            SendTelemetry();
        }

        // 1Hz 打印运行状态（仅在推流或急停触发期间输出，避免刷屏）
        if((tick % 50) == 0 && streaming_.load())
        {
            uint32_t rxRate = safety_.TakeRxCmdCount();
            SimRobot::Snapshot snap = robot_.GetSnapshot();
            uint64_t curFrames = camera_ ? camera_->PushedFrames() : 0;
            uint64_t fps = curFrames - lastFrames;
            lastFrames = curFrames;

            printf("[Robot %s] stream=%s estop=%d(%s) cmd_rx=%u/s v=%.2f w=%.2f pan=%.1f tilt=%.1f seq=%u fps=%llu\n",
                   cfg_.code.c_str(),
                   streaming_.load() ? "ON" : "OFF",
                   snap.estop ? 1 : 0, ReasonName(snap.estop_reason),
                   rxRate,
                   snap.linear, snap.angular,
                   snap.pan_deg, snap.tilt_deg,
                   out.last_seq,
                   static_cast<unsigned long long>(fps));
        }

        ++tick;
        auto now = std::chrono::steady_clock::now();
        if(nextTick > now)
        {
            std::this_thread::sleep_until(nextTick);
        }
        else if((now - nextTick) > std::chrono::milliseconds(100))
        {
            nextTick = now;
        }
    }
    if (cfg_.publish_motion) cfg_.publish_motion(TeleopSafety::Output{});
}
