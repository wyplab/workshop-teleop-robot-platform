#ifndef LOADBANCESERVER_H_
#define LOADBANCESERVER_H_
#include <map>
#include <mutex>
#include <memory>
#include "../EdoyunNet/TcpServer.h"
#include "loaddefine.h"

class LoadBanceServer : public TcpServer,
                        public std::enable_shared_from_this<LoadBanceServer>
{
public:
    static std::shared_ptr<LoadBanceServer> Create(EventLoop* eventloop);
    ~LoadBanceServer();

private:
    friend class LoadBanceConnection;
    explicit LoadBanceServer(EventLoop* eventloop);
    virtual TcpConnection::Ptr OnConnect(int socket, TaskScheduler* scheduler) override;

    // 上报 / 移除 / 选择
    void UpdateMonitor(const int fd, const Monitor_body& info);
    void RemoveMonitor(const int fd);
    Monitor_body GetMonitorInfo();

private:
    EventLoop* loop_;
    std::mutex mutex_;
    std::map<int, Monitor_body> monitorInfos_;   // 按值保存，不持有读缓冲里的指针
};
#endif
