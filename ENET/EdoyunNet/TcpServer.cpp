#include "TcpServer.h"
#include "Acceptor.h"
#include "EventLoop.h"
#include <stdio.h>
#include <unistd.h>

TcpServer::TcpServer(EventLoop *eventloop)
    : loop_(eventloop)
    , port_(0)
    , acceptor_(new Acceptor(eventloop))
{
    acceptor_->SetNewConnectCallback([this](int fd) {
        auto scheduler = loop_->GetSubScheduler();
        if(!scheduler)
        {
            ::close(fd);
            return;
        }

        // Connection construction and registration belong to the selected
        // Sub-Reactor. Post() wakes it through eventfd.
        scheduler->Post([this, fd, scheduler]() {
            TcpConnection::Ptr conn = this->OnConnect(fd, scheduler.get());
            if(conn)
            {
                this->AddConnection(fd, conn);
                conn->SetDisConnectCallback([this](TcpConnection::Ptr c) {
                    this->RemoveConnection(c->GetSocket());
                });
                conn->StartReading();
            }
            else
            {
                ::close(fd);
            }
        });
    });
}

TcpServer::~TcpServer()
{
    Stop();
}

bool TcpServer::Start(std::string ip, uint16_t port)
{
    if(is_stared_)
    {
        return true;
    }

    int ret = acceptor_->Listen(ip, port);
    printf("TcpServer::Start ip=%s port=%u ret=%d\r\n", ip.c_str(), port, ret);
    if(ret < 0)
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
    if(!is_stared_)
    {
        return;
    }
    is_stared_ = false;

    // 先把连接列表拷出来、清空，再逐个断开。
    // 断开时会回调 RemoveConnection 去改 connects_，不能在遍历中直接改容器。
    std::vector<TcpConnection::Ptr> conns;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conns.reserve(connects_.size());
        for(auto& item : connects_)
        {
            conns.push_back(item.second);
        }
        connects_.clear();
    }

    for(auto& conn : conns)
    {
        if(conn)
        {
            conn->DisConnect();
        }
    }

    acceptor_->Close();
}

TcpConnection::Ptr TcpServer::OnConnect(int fd, TaskScheduler* scheduler)
{
    TcpConnection::Ptr conn =
        std::make_shared<TcpConnection>(scheduler, fd);

    conn->SetReadCallback([this](TcpConnection::Ptr c, BufferReader& buffer) {
        return this->OnMessage(c, buffer);
    });
    return conn;
}

bool TcpServer::OnMessage(TcpConnection::Ptr conn, BufferReader& buffer)
{
    std::string message;
    buffer.ReadAll(message);
    if(message.empty())
    {
        return true;
    }

    printf("[recv fd=%d] %s\n", conn->GetSocket(), message.c_str());
    conn->Send(message.data(), static_cast<uint32_t>(message.size()));
    return true;
}

void TcpServer::AddConnection(int fd, TcpConnection::Ptr conn)
{
    std::lock_guard<std::mutex> lock(mutex_);
    connects_.emplace(fd, conn);
}

void TcpServer::RemoveConnection(int fd)
{
    std::lock_guard<std::mutex> lock(mutex_);
    connects_.erase(fd);
}
