#ifndef _LOGIN_TCP_CLIENT_H_
#define _LOGIN_TCP_CLIENT_H_

#include "define.h"
#include <cstdio>
#include <string>

class TcpClient
{
public:
    TcpClient();
    ~TcpClient();

    void Create(const std::string& advertiseIp = "127.0.0.1", uint16_t advertisePort = 9867);
    bool Connect(const std::string& ip, uint16_t port);
    void Close();
    bool IsConnected() const { return isConnect_; }
    void getMonitorInfo();

protected:
    void get_mem_usage();
    void Send(const uint8_t* data, uint32_t size);

private:
    FILE* file_;
    bool isConnect_;
    int sockfd_;
    struct sysinfo info_;
    Monitor_body Monitor_info_;
};

#endif
