#ifndef _LOGINCONNECTION_H_
#define _LOGINCONNECTION_H_
#include <string>
#include "../EdoyunNet/TcpConnection.h"
#include "define.h"

class LoginConnection : public TcpConnection
{
public:
    LoginConnection(TaskScheduler* scheduler,
                    int socket,
                    const std::string& sigIp = "127.0.0.1",
                    uint16_t sigPort = 6539);
    ~LoginConnection();
protected:
    bool IsTimeout(uint64_t timestamp);
    bool OnRead(BufferReader& buffer);
    // 返回 false 表示需要等待更多数据
    bool HandleMessage(BufferReader& buffer);
    void Clear();
private:
    void HandleRegister(const packet_head* data);
    void HandleLogin(const packet_head* data);
    void HandleDestory(const packet_head* data);

    std::string sig_ip_;
    uint16_t sig_port_;
};
#endif
