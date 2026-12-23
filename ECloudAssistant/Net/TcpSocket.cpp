#include "TcpSocket.h"

void SocketUtil::SetNonBlock(int sockfd)
{
    unsigned long on = 1;
    ioctlsocket(sockfd, FIONBIO, &on);
}

void SocketUtil::SetBlock(int sockfd)
{
    unsigned long on = 0;
    ioctlsocket(sockfd, FIONBIO, &on);
}

void SocketUtil::SetReuseAddr(int sockfd)
{
    int on = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
}

void SocketUtil::SetReusePort(int sockfd)
{
    // Windows 没有 SO_REUSEPORT，保留空实现
    (void)sockfd;
}

void SocketUtil::SetKeepAlive(int sockfd)
{
    int on = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&on), sizeof(on));
}

void SocketUtil::SetNoDelay(int sockfd)
{
    int on = 1;
    setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
}

void SocketUtil::SetSendBufSize(int sockfd, int size)
{
    setsockopt(sockfd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&size), sizeof(size));
}

void SocketUtil::SetRecvBufSize(int sockfd, int size)
{
    setsockopt(sockfd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&size), sizeof(size));
}

TcpSocket::TcpSocket()
{
}

TcpSocket::~TcpSocket()
{
    Close();
}

int TcpSocket::Create()
{
    if (sockfd_ != -1)
    {
        Close();
    }
    sockfd_ = static_cast<int>(::socket(AF_INET, SOCK_STREAM, 0));
    return sockfd_;
}

bool TcpSocket::Bind(std::string ip, short port)
{
    if (sockfd_ == -1)
    {
        return false;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr(ip.c_str());
    addr.sin_port = htons(static_cast<uint16_t>(port));

    return ::bind(sockfd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != -1;
}

bool TcpSocket::Listen(int backlog)
{
    if (sockfd_ == -1)
    {
        return false;
    }
    return ::listen(sockfd_, backlog) != -1;
}

bool TcpSocket::Connect(std::string ip, uint16_t port, int timeout)
{
    (void)timeout;

    if (sockfd_ == -1)
    {
        sockfd_ = static_cast<int>(::socket(AF_INET, SOCK_STREAM, 0));
        if (sockfd_ == -1)
        {
            return false;
        }
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = inet_addr(ip.c_str());

    return ::connect(sockfd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != -1;
}

int TcpSocket::Accept()
{
    struct sockaddr_in addr = {0};
    int addrlen = sizeof(addr);
    return static_cast<int>(::accept(sockfd_, reinterpret_cast<struct sockaddr*>(&addr), &addrlen));
}

void TcpSocket::Close()
{
    if (sockfd_ != -1)
    {
        ::closesocket(sockfd_);
        sockfd_ = -1;
    }
}

int TcpSocket::Release()
{
    int fd = sockfd_;
    sockfd_ = -1;
    return fd;
}

void TcpSocket::ShutdownWrite()
{
    if (sockfd_ != -1)
    {
        // 原实现这里顺手把 sockfd_ 置成 -1，fd 就再也关不掉了，
        // 同时也让后续 Close() 变成空操作，等于泄漏一个套接字。
        ::shutdown(sockfd_, SD_SEND);
    }
}
