#include "TcpServer.h"
#include "Acceptor.h"
#include "EventLoop.h"

TcpServer::TcpServer(EventLoop* eventloop)
    : loop_(eventloop)
    , port_(0)
    , acceptor_(new Acceptor(eventloop))
{
    acceptor_->SetNewConnectCallback([this](int fd) {
        TcpConnection::Ptr conn = this->OnConnect(fd);
        if (conn)
        {
            this->AddConnection(fd, conn);
            conn->SetDisConnectCallback([this](TcpConnection::Ptr conn) {
                int fd = conn->GetSocket();
                this->RemoveConnection(fd);
            });
        }
    });
}

TcpServer::~TcpServer()
{
    Stop();
}

bool TcpServer::Start(std::string ip, uint16_t port)
{
    // 原来这里先 Stop() 再判断 is_stared_，重复 Start 会白白断开所有连接
    if (is_stared_)
    {
        return true;
    }

    if (acceptor_->Listen(ip, port) < 0)
    {
        return false;
    }

    port_ = port;
    ip_ = ip;
    is_stared_ = true;
    return true;
}

void TcpServer::Stop()
{
    if (!is_stared_)
    {
        return;
    }
    is_stared_ = false;

    // 先把表整体取走再逐个断开。
    // 原实现在 for 里调 DisConnect()，其回调会 RemoveConnection(fd) 去 erase 同一个表，
    // 属于遍历中修改容器，是未定义行为。
    std::unordered_map<int, TcpConnection::Ptr> copied;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        copied.swap(connects_);
    }

    for (auto& item : copied)
    {
        if (item.second)
        {
            item.second->DisConnect();
        }
    }

    acceptor_->Close();
}

TcpConnection::Ptr TcpServer::OnConnect(int fd)
{
    return std::make_shared<TcpConnection>(loop_->GetTaskSchduler().get(), fd);
}

void TcpServer::AddConnection(int fd, TcpConnection::Ptr conn)
{
    std::lock_guard<std::mutex> lock(mutex_);
    connects_[fd] = conn;
}

void TcpServer::RemoveConnection(int fd)
{
    std::lock_guard<std::mutex> lock(mutex_);
    connects_.erase(fd);
}
