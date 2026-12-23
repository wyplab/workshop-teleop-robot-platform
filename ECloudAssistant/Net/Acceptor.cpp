#include "Acceptor.h"
#include "EventLoop.h"

Acceptor::Acceptor(EventLoop* eventloop)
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
    if (tcp_socket_->GetSocket() != -1)
    {
        tcp_socket_->Close();
    }

    int fd = tcp_socket_->Create();
    if (fd == -1)
    {
        return -1;
    }

    channelPtr_.reset(new Channel(fd));
    SocketUtil::SetNonBlock(fd);
    SocketUtil::SetReuseAddr(fd);
    SocketUtil::SetReusePort(fd);

    if (!tcp_socket_->Bind(ip, port))
    {
        tcp_socket_->Close();
        return -2;
    }

    if (!tcp_socket_->Listen(1024))
    {
        tcp_socket_->Close();
        return -3;
    }

    channelPtr_->SetReadCallback([this]() { this->OnAccept(); });
    channelPtr_->EnableReading();
    loop_->UpdateChannel(channelPtr_);
    return 0;
}

void Acceptor::Close()
{
    if (channelPtr_ && tcp_socket_->GetSocket() != -1)
    {
        loop_->RemoveChannel(channelPtr_);
        tcp_socket_->Close();
    }
}

void Acceptor::OnAccept()
{
    // 一次事件里可能已经积压了多个连接，必须循环 accept 到没有为止，
    // 否则剩下的连接要等下一个可读事件，高并发下会明显延迟。
    for (;;)
    {
        int fd = tcp_socket_->Accept();
        if (fd == -1 || fd == INVALID_SOCKET)
        {
            break;
        }

        if (new_connectCb_)
        {
            new_connectCb_(fd);
        }
    }
}
