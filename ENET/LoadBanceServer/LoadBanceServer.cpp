#include "LoadBanceServer.h"
#include "LoadBanceConnection.h"
#include "../EdoyunNet/EventLoop.h"
#include <vector>
#include <cstdio>

std::shared_ptr<LoadBanceServer> LoadBanceServer::Create(EventLoop *eventloop)
{
    return std::shared_ptr<LoadBanceServer>(new LoadBanceServer(eventloop));
}

LoadBanceServer::LoadBanceServer(EventLoop *eventloop)
    : TcpServer(eventloop)
    , loop_(eventloop)
{
}

LoadBanceServer::~LoadBanceServer()
{
    // monitorInfos_ 现在按值存储，不需要手动 delete
}

TcpConnection::Ptr LoadBanceServer::OnConnect(int socket, TaskScheduler* scheduler)
{
    return std::make_shared<LoadBanceConnection>(shared_from_this(),
                                                 scheduler,
                                                 socket);
}

void LoadBanceServer::UpdateMonitor(const int fd, const Monitor_body &info)
{
    std::lock_guard<std::mutex> lock(mutex_);
    monitorInfos_[fd] = info;
}

void LoadBanceServer::RemoveMonitor(const int fd)
{
    std::lock_guard<std::mutex> lock(mutex_);
    monitorInfos_.erase(fd);
}

Monitor_body LoadBanceServer::GetMonitorInfo()
{
    std::lock_guard<std::mutex> lock(mutex_);

    Monitor_body best;
    bool found = false;

    for(const auto& item : monitorInfos_)
    {
        if(!found || item.second.mem < best.mem)
        {
            best = item.second;
            found = true;
        }
    }

    // 没有任何节点上报时，best 保持默认值（port = 0），由调用方判定为失败
    return best;
}
