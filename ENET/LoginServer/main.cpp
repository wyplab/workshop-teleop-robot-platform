#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <chrono>
#include "../EdoyunNet/EventLoop.h"
#include "LoginServer.h"

namespace
{
    std::atomic<bool> g_running(true);
    void HandleSignal(int) { g_running.store(false); }

    bool ParseHostPort(const std::string& s, std::string& host, uint16_t& port)
    {
        size_t pos = s.rfind(':');
        if (pos == std::string::npos || pos == 0 || pos + 1 >= s.size()) return false;
        host = s.substr(0, pos);
        int p = std::atoi(s.substr(pos + 1).c_str());
        if (p <= 0 || p > 65535) return false;
        port = static_cast<uint16_t>(p);
        return true;
    }
}

// 用法：LoginSvr [bind_ip=0.0.0.0] [port=9867] [--lb 127.0.0.1:8523] [--advertise-ip 127.0.0.1] [--sig 127.0.0.1:6539]
int main(int argc, char* argv[])
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    std::string bindIp = "0.0.0.0";
    uint16_t port = 9867;
    LoginServer::Config cfg;

    int positional = 0;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--lb") == 0 && i + 1 < argc)
        {
            ParseHostPort(argv[++i], cfg.lb_ip, cfg.lb_port);
        }
        else if (std::strcmp(argv[i], "--sig") == 0 && i + 1 < argc)
        {
            ParseHostPort(argv[++i], cfg.sig_ip, cfg.sig_port);
        }
        else if (std::strcmp(argv[i], "--advertise-ip") == 0 && i + 1 < argc)
        {
            cfg.advertise_ip = argv[++i];
        }
        else if (positional == 0)
        {
            bindIp = argv[i];
            ++positional;
        }
        else if (positional == 1)
        {
            port = static_cast<uint16_t>(std::atoi(argv[i]));
            ++positional;
        }
    }
    cfg.advertise_port = port;

    EventLoop loop(1);
    auto login_server = LoginServer::Create(&loop, cfg);
    if (!login_server->Start(bindIp, port))
    {
        printf("LoginServer failed on %s:%u\n", bindIp.c_str(), port);
        return 1;
    }
    printf("LoginServer listening on %s:%u (lb=%s:%u sig=%s:%u advertise=%s:%u)\n",
           bindIp.c_str(), port,
           cfg.lb_ip.c_str(), cfg.lb_port,
           cfg.sig_ip.c_str(), cfg.sig_port,
           cfg.advertise_ip.c_str(), cfg.advertise_port);

    while (g_running.load())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return 0;
}
