#ifndef _TCPSERVER_H_
#define _TCPSERVER_H_
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "TcpConnection.h"

class EventLoop;
class Acceptor;
class TaskScheduler;

class TcpServer
{
public:
    TcpServer(EventLoop* eventloop);
    virtual ~TcpServer();

    virtual bool Start(std::string ip, uint16_t port);
    virtual void Stop();

    inline std::string GetIPAddres() const { return ip_; }
    inline uint16_t GetPort() const { return port_; }

protected:
    virtual TcpConnection::Ptr OnConnect(int fd, TaskScheduler* scheduler);
    virtual bool OnMessage(TcpConnection::Ptr conn, BufferReader& buffer);
    virtual void AddConnection(int fd, TcpConnection::Ptr conn);
    virtual void RemoveConnection(int fd);

private:
    EventLoop* loop_;
    uint16_t port_ = 0;
    std::string ip_;
    std::unique_ptr<Acceptor> acceptor_;
    bool is_stared_ = false;

    std::mutex mutex_;
    std::unordered_map<int, TcpConnection::Ptr> connects_;
};
#endif
