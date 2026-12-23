#include "TcpSocket.h"
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <cerrno>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

void SocketUtil::SetNonBlock(int sockfd)
{
    int flags = fcntl(sockfd, F_GETFL, 0);
    if(flags < 0)
    {
        return;
    }
    fcntl(sockfd, F_SETFL, flags | O_NONBLOCK);
}

void SocketUtil::SetBlock(int sockfd)
{
    int flags = fcntl(sockfd, F_GETFL, 0);
    if(flags < 0)
    {
        return;
    }
    fcntl(sockfd, F_SETFL, flags & (~O_NONBLOCK));
}

void SocketUtil::SetReuseAddr(int sockfd)
{
    int on = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, (const void*)&on, sizeof(on));
}

void SocketUtil::SetReusePort(int sockfd)
{
    int on = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEPORT, (const void*)&on, sizeof(on));
}

void SocketUtil::SetKeepAlive(int sockfd)
{
    int on = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE, (const void*)&on, sizeof(on));
}

void SocketUtil::SetNoDelay(int sockfd)
{
    int on = 1;
    setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, (const void*)&on, sizeof(on));
}

void SocketUtil::SetSendBufSize(int sockfd, int size)
{
    setsockopt(sockfd, SOL_SOCKET, SO_SNDBUF, (const void*)&size, sizeof(size));
}

void SocketUtil::SetRecvBufSize(int sockfd, int size)
{
    setsockopt(sockfd, SOL_SOCKET, SO_RCVBUF, (const void*)&size, sizeof(size));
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
    sockfd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    return sockfd_;
}

bool TcpSocket::Bind(std::string ip, short port)
{
    if(sockfd_ == -1)
    {
        return false;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr(ip.c_str());
    addr.sin_port = htons(port);

    if(::bind(sockfd_, (struct sockaddr*)&addr, sizeof(addr)) == -1)
    {
        return false;
    }
    return true;
}

bool TcpSocket::Connect(const std::string& host, unsigned short port, int timeoutMs)
{
    addrinfo hints{}, *addresses = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &addresses) != 0) return false;
    SocketUtil::SetNonBlock(sockfd_);
    int result = ::connect(sockfd_, addresses->ai_addr, addresses->ai_addrlen);
    int error = errno;
    freeaddrinfo(addresses);
    if (result == 0) return true;
    if (error != EINPROGRESS) return false;
    pollfd event{sockfd_, POLLOUT, 0};
    socklen_t len = sizeof(error);
    return poll(&event, 1, timeoutMs) > 0 &&
           getsockopt(sockfd_, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && error == 0;
}

bool TcpSocket::Listen(int backlog)
{
    if(sockfd_ == -1)
    {
        return false;
    }
    if(::listen(sockfd_, backlog) == -1)
    {
        return false;
    }
    return true;
}

int TcpSocket::Accept()
{
    struct sockaddr_in addr;
    socklen_t addrlen = sizeof(addr);

    // accept4：新连接直接带上非阻塞和 CLOEXEC，避免额外的 fcntl
    int fd = ::accept4(sockfd_, (struct sockaddr*)&addr, &addrlen,
                       SOCK_NONBLOCK | SOCK_CLOEXEC);
    return fd;
}

void TcpSocket::Close()
{
    if(sockfd_ != -1)
    {
        ::close(sockfd_);
        sockfd_ = -1;
    }
}

void TcpSocket::ShutdownWrite()
{
    if(sockfd_ != -1)
    {
        ::shutdown(sockfd_, SHUT_WR);
        // 注意：SHUT_WR 只关写方向，fd 仍然需要 close，不能在这里置 -1
    }
}
