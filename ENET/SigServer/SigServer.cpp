#include "SigServer.h"
#include "SigConnection.h"
#include "ConnectionManager.h"
#include "../EdoyunNet/EventLoop.h"
#include <vector>
#include <cstdlib>
#include <cstdio>

std::mutex SigServer::rtmp_base_mutex_;
std::string SigServer::rtmp_base_url_ = "rtmp://127.0.0.1:1935/live";

void SigServer::SetRtmpBaseUrl(const std::string& url)
{
    std::lock_guard<std::mutex> lock(rtmp_base_mutex_);
    rtmp_base_url_ = url;
    while(!rtmp_base_url_.empty() && rtmp_base_url_.back() == '/')
    {
        rtmp_base_url_.pop_back();
    }
}

std::string SigServer::GetRtmpBaseUrl()
{
    std::lock_guard<std::mutex> lock(rtmp_base_mutex_);
    return rtmp_base_url_;
}

std::shared_ptr<SigServer> SigServer::Create(EventLoop *eventloop)
{
    std::shared_ptr<SigServer> server(new SigServer(eventloop));

    // 100ms 周期巡检：每轮检查遥操作看门狗，每秒检查心跳超时与离线会话宽限
    // 用 weak_ptr 捕获，避免定时器把已销毁的服务器吊住
    std::weak_ptr<SigServer> weak = server;
    server->timer_id_ = eventloop->AddTimer([weak]() -> bool {
        auto self = weak.lock();
        if(!self)
        {
            return false;   // 服务器已销毁，定时器自行结束
        }
        self->OnPeriodicCheck();
        return true;
    }, static_cast<uint32_t>(WATCHDOG_INTERVAL_MS));

    return server;
}

SigServer::SigServer(EventLoop *eventloop)
    : TcpServer(eventloop)
    , loop_(eventloop)
    , last_hb_check_ms_(NowMillis())
{
}

SigServer::~SigServer()
{
    if(loop_ && timer_id_ != 0)
    {
        loop_->RemoveTimer(timer_id_);
        timer_id_ = 0;
    }
}

TcpConnection::Ptr SigServer::OnConnect(int socket, TaskScheduler* scheduler)
{
    static const bool sim = [] {
        const char* opt = std::getenv("TELEOP_SIM_HANDOFF");
        const bool enabled = opt && std::string(opt) == "1";
        printf("[SimStop] simulated handoff: %s\n", enabled ? "ON" : "OFF");
        return enabled;
    }();
    return std::make_shared<SigConnection>(scheduler, socket, sim);
}

void SigServer::OnPeriodicCheck()
{
    int64_t now = NowMillis();
    CheckTeleopWatchdog(now);

    if((now - last_hb_check_ms_) >= HEARTBEAT_INTERVAL_MS)
    {
        last_hb_check_ms_ = now;
        CheckHeartbeatAndOffline(now);
    }
}

void SigServer::CheckTeleopWatchdog(int64_t now)
{
    std::vector<std::shared_ptr<SigConnection>> expired, publishers;
    ConnectionManager::GetInstance()->ForEach(
        [&expired, &publishers, now](const std::string&, const TcpConnection::Ptr& conn) {
            auto sig = std::dynamic_pointer_cast<SigConnection>(conn);
            if(sig && sig->GetRoleState() == PUSHER) publishers.push_back(sig);
            if(sig && sig->IsTeleopTimeout(now, TELEOP_TIMEOUT_MS))
            {
                expired.push_back(sig);
            }
        });

    for(auto& sig : publishers) sig->PollStopProof(now);
    for(auto& sig : expired)
    {
        sig->OnTeleopTimeout(now);
    }
}

void SigServer::CheckHeartbeatAndOffline(int64_t now)
{
    // 1. 心跳超时的在线连接
    std::vector<TcpConnection::Ptr> timeouts;
    ConnectionManager::GetInstance()->ForEach(
        [&timeouts, now](const std::string& code, const TcpConnection::Ptr& conn) {
            auto sig = std::dynamic_pointer_cast<SigConnection>(conn);
            if(sig && sig->IsHeartbeatTimeout(now, HEARTBEAT_TIMEOUT_MS))
            {
                printf("心跳超时，断开 code=%s\n", code.c_str());
                timeouts.push_back(conn);
            }
        });

    for(auto& conn : timeouts)
    {
        conn->DisConnect();
    }

    // 2. 断线宽限期已过的会话：通知其订阅方该设备已离线
    auto expired = ConnectionManager::GetInstance()->TakeExpired(now);
    for(auto& item : expired)
    {
        printf("断线会话过期 code=%s\n", item.first.c_str());
        SigConnection::NotifyOffline(item.first, item.second.peers);
    }
}
