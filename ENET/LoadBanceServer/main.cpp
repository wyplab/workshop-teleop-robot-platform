#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <chrono>
#include "LoadBanceServer.h"
#include "../EdoyunNet/EventLoop.h"

namespace
{
    std::atomic<bool> g_running(true);
    void HandleSignal(int) { g_running.store(false); }
}

// 用法：LoadBanceSvr [bind_ip=0.0.0.0] [port=8523] [monitor_port=8524]
int main(int argc, char* argv[])
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    std::string bindIp = (argc > 1) ? argv[1] : "0.0.0.0";
    uint16_t port = (argc > 2) ? static_cast<uint16_t>(std::atoi(argv[2])) : 8523;

    EventLoop loop(1);
    auto loadServer = LoadBanceServer::Create(&loop);
    if(!loadServer->Start(bindIp, port))
    {
        printf("LoadBanceServer failed on %s:%u\n", bindIp.c_str(), port);
        return 1;
    }
    printf("LoadBanceServer listening on %s:%u\n", bindIp.c_str(), port);

    while(g_running.load())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return 0;
}