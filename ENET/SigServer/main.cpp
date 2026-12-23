#include "../EdoyunNet/EventLoop.h"
#include "SigServer.h"
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <chrono>

namespace
{
    std::atomic<bool> g_running(true);
    void HandleSignal(int) { g_running.store(false); }
}

// 用法：SigSvr [bind_ip=0.0.0.0] [port=6539] [rtmp_base=rtmp://127.0.0.1:1935/live]
int main(int argc, char* argv[])
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    std::string bindIp = (argc > 1) ? argv[1] : "0.0.0.0";
    uint16_t port = (argc > 2) ? static_cast<uint16_t>(std::atoi(argv[2])) : 6539;
    std::string rtmpBase = "rtmp://127.0.0.1:1935/live";
    if(const char* envBase = std::getenv("SIG_RTMP_BASE"))
    {
        if(*envBase != '\0')
        {
            rtmpBase = envBase;
        }
    }
    if(argc > 3)
    {
        rtmpBase = argv[3];
    }

    SigServer::SetRtmpBaseUrl(rtmpBase);

    EventLoop loop(1);
    auto sig_server = SigServer::Create(&loop);
    if(!sig_server->Start(bindIp, port))
    {
        printf("sig server failed on %s:%u\n", bindIp.c_str(), port);
        return 1;
    }
    printf("sig server listening on %s:%u (rtmp_base=%s)\n",
           bindIp.c_str(), port, SigServer::GetRtmpBaseUrl().c_str());

    while(g_running.load())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    printf("sig server exiting\n");
    return 0;
}

