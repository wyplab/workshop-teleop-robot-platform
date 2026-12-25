#ifndef _LOGINSERVER_H_
#define _LOGINSERVER_H_

#include <string>
#include <memory>
#include "../EdoyunNet/TcpServer.h"
#include "TcpClient.h"

class LoginServer : public TcpServer
{
public:
    struct Config
    {
        std::string lb_ip = "127.0.0.1";
        uint16_t    lb_port = 8523;
        std::string advertise_ip = "127.0.0.1";
        uint16_t    advertise_port = 9867;
        std::string sig_ip = "127.0.0.1";
        uint16_t    sig_port = 6539;
    };

    static std::shared_ptr<LoginServer> Create(EventLoop* eventloop);
    static std::shared_ptr<LoginServer> Create(EventLoop* eventloop, const Config& cfg);
    ~LoginServer();

private:
    LoginServer(EventLoop* eventloop, const Config& cfg);
    virtual TcpConnection::Ptr OnConnect(int socket, TaskScheduler* scheduler) override;

    Config cfg_;
    TimerId id_ = 0;
    EventLoop* loop_;
    std::unique_ptr<TcpClient> client_;
};

#endif
