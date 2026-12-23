#include "Acceptor.h"
#include "EventLoop.h"
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>

Acceptor::Acceptor(EventLoop *eventloop)
    : loop_(eventloop)
    , tcp_socket_(new TcpSocket())
{
}

Acceptor::~Acceptor()
{
    Close();
}

int Acceptor::Listen(std::string ip, uint16_t port)
{
    // 1. 关闭已存在的监听 fd，避免重复监听
    if(tcp_socket_->GetSocket() > 0)
    {
        tcp_socket_->Close();
    }

    // 2. 创建 TCP 套接字
    int fd = tcp_socket_->Create();
    if(fd < 0)
    {
        printf("socket error %d msg:%s\r\n", errno, strerror(errno));
        return -3;
    }

    // 3. 创建事件通道，绑定监听 fd
    channelPtr_.reset(new Channel(fd));

    // 4~6. 非阻塞 + 地址复用 + 端口复用
    SocketUtil::SetNonBlock(fd);
    SocketUtil::SetReuseAddr(fd);
    SocketUtil::SetReusePort(fd);

    // 7. 绑定
    if(!tcp_socket_->Bind(ip, port))
    {
        printf("Bind error %d msg:%s\r\n", errno, strerror(errno));
        return -1;
    }

    // 8. 监听
    if(!tcp_socket_->Listen(1024))
    {
        printf("Listen error %d\r\n", errno);
        return -2;
    }

    channelPtr_->SetReadCallback([this]() { this->OnAccept(); });
    channelPtr_->EnableReading();
    loop_->UpdateChannel(channelPtr_);

    return 0;
}

void Acceptor::Close()
{
    if(tcp_socket_ && tcp_socket_->GetSocket() > 0)
    {
        if(channelPtr_)
        {
            loop_->RemoveChannel(channelPtr_);
        }
        tcp_socket_->Close();
    }
}

void Acceptor::OnAccept()
{
    // 一次性把已完成队列里的连接都取出来，否则水平触发下会反复进回调
    while(true)
    {
        int fd = tcp_socket_->Accept();
        if(fd < 0)
        {
            // EAGAIN / EWOULDBLOCK：本轮 accept 完了
            if(errno == EINTR)
            {
                continue;
            }
            break;
        }

        if(new_connectCb_)
        {
            new_connectCb_(fd);
        }
        else
        {
            ::close(fd);
        }
    }
}
