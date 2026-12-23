#ifndef _TCPSOCKET_H_
#define _TCPSOCKET_H_
#include <string>
 
class SocketUtil
{
public:
    static void SetNonBlock(int sockfd);
    static void SetBlock(int sockfd);
    static void SetReuseAddr(int sockfd);
    static void SetReusePort(int sockfd);
    static void SetKeepAlive(int sockfd);
    static void SetNoDelay(int sockfd);
    static void SetSendBufSize(int sockfd, int size);
    static void SetRecvBufSize(int sockfd, int size);
};

//  TCP socket 的生命周期封装
class TcpSocket
{
public:
    TcpSocket();
    virtual ~TcpSocket();
    int Create();
    bool Bind(std::string ip, short port);
    bool Listen(int backlog);
    int  Accept();
    bool Connect(const std::string& host, unsigned short port, int timeoutMs);
    int Release() { int fd = sockfd_; sockfd_ = -1; return fd; }
    void Close();
    void ShutdownWrite();
    int GetSocket() const { return sockfd_; }
private:
    int sockfd_ = -1; 
};
#endif