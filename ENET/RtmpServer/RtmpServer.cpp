#include "RtmpServer.h"
#include "../EdoyunNet/EventLoop.h"
#include "RtmpConnection.h"
#include <cstdio>
#include <sys/stat.h>

std::shared_ptr<RtmpServer> RtmpServer::Create(EventLoop* eventloop)
{
    std::shared_ptr<RtmpServer> server(new RtmpServer(eventloop));
    return server;
}

RtmpServer::RtmpServer(EventLoop* eventloop)
    : TcpServer(eventloop)
    , loop_(eventloop)
{
}

RtmpServer::~RtmpServer()
{
}

void RtmpServer::SetEventCallback(const EventCallback& cb)
{
    std::lock_guard<std::mutex> lock(mutex_);
    event_callbacks_.push_back(cb);
}

void RtmpServer::SetRecordDir(const std::string& dir)
{
    if (!dir.empty())
    {
        ::mkdir(dir.c_str(), 0755);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    record_dir_ = dir;
}

std::string RtmpServer::GetRecordDir()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return record_dir_;
}

void RtmpServer::SetRecordSegmentSec(uint32_t sec)
{
    std::lock_guard<std::mutex> lock(mutex_);
    record_segment_sec_ = sec;
}

uint32_t RtmpServer::GetRecordSegmentSec()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return record_segment_sec_;
}

RtmpSession::Ptr RtmpServer::GetSession(const std::string& stream_path)
{
    RtmpSession::Ptr session;
    bool created = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto iter = rtmp_sessions_.find(stream_path);
        if (iter != rtmp_sessions_.end())
        {
            session = iter->second.lock();
        }
        if (!session)
        {
            std::weak_ptr<RtmpServer> weak_server = shared_from_this();
            std::string rec_dir = record_dir_;
            uint64_t seg_ms = static_cast<uint64_t>(record_segment_sec_) * 1000ULL;
            session = RtmpSession::Ptr(
                new RtmpSession(stream_path, rec_dir, seg_ms),
                [weak_server, stream_path](RtmpSession* raw) {
                    delete raw;
                    if (auto svr = weak_server.lock())
                    {
                        svr->OnSessionDestroyed(stream_path);
                    }
                });
            rtmp_sessions_[stream_path] = session;
            created = true;
        }
    }

    if (created)
    {
        NotifyEvent("session.create", stream_path);
    }
    return session;
}

RtmpSession::Ptr RtmpServer::FindSession(const std::string& stream_path)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto iter = rtmp_sessions_.find(stream_path);
    if (iter == rtmp_sessions_.end())
    {
        return nullptr;
    }
    auto session = iter->second.lock();
    if (!session)
    {
        rtmp_sessions_.erase(iter);
    }
    return session;
}

void RtmpServer::OnSessionDestroyed(const std::string& stream_path)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto iter = rtmp_sessions_.find(stream_path);
        // 仅当表项已过期时才删除，避免并发重建的新会话被误删（ABA 保护）
        if (iter != rtmp_sessions_.end() && iter->second.expired())
        {
            rtmp_sessions_.erase(iter);
        }
    }

    NotifyEvent("session.destroy", stream_path);
}

bool RtmpServer::HasPublisher(const std::string& stream_path)
{
    RtmpSession::Ptr session = FindSession(stream_path);
    if (!session)
    {
        return false;
    }
    return session->GetPublisher() != nullptr;
}

bool RtmpServer::HasSession(const std::string& stream_path)
{
    return FindSession(stream_path) != nullptr;
}

void RtmpServer::NotifyEvent(std::string type, std::string stream_path)
{
    // 拷贝一份回调再执行，避免回调里再调用 SetEventCallback 之类造成自死锁
    std::vector<EventCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks = event_callbacks_;
    }

    for (auto& event_cb : callbacks)
    {
        if (event_cb)
        {
            event_cb(type, stream_path);
        }
    }
}

TcpConnection::Ptr RtmpServer::OnConnect(int socket, TaskScheduler* scheduler)
{
    return std::make_shared<RtmpConnection>(shared_from_this(),
                                            scheduler,
                                            socket);
}
