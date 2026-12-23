#include "RobotSigClient.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace
{
    std::atomic<bool> g_running(true);
    void HandleSignal(int) { g_running.store(false); }

    bool ParseHostPort(const std::string& s, std::string& host, uint16_t& port)
    {
        size_t pos = s.rfind(':');
        if(pos == std::string::npos || pos == 0 || pos + 1 >= s.size())
        {
            return false;
        }
        host = s.substr(0, pos);
        port = static_cast<uint16_t>(std::atoi(s.substr(pos + 1).c_str()));
        return port > 0;
    }
}

// 用法：RobotSim [--sig 127.0.0.1:6539] [--code robot01] [--rtmp-base rtmp://127.0.0.1:1935/live] [--cmd-timeout 500] [--no-video]
int main(int argc, char* argv[])
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    RobotSigClient::Config cfg;
    for(int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if(arg == "--sig" && i + 1 < argc)
        {
            if(!ParseHostPort(argv[++i], cfg.sig_ip, cfg.sig_port))
            {
                printf("无效的 --sig 参数，应为 ip:port\n");
                return 1;
            }
        }
        else if(arg == "--code" && i + 1 < argc)
        {
            cfg.code = argv[++i];
        }
        else if(arg == "--rtmp-base" && i + 1 < argc)
        {
            cfg.rtmp_base = argv[++i];
        }
        else if(arg == "--cmd-timeout" && i + 1 < argc)
        {
            cfg.cmd_timeout_ms = std::atoll(argv[++i]);
        }
        else if(arg == "--record-dir" && i + 1 < argc)
        {
            cfg.record_dir = argv[++i];
        }
        else if(arg == "--drop-video-after" && i + 1 < argc)
        {
            cfg.drop_video_after_ms = std::atoll(argv[++i]);
        }
        else if(arg == "--no-video")
        {
            cfg.no_video = true;
        }
        else if(arg == "--help" || arg == "-h")
        {
            printf("用法: %s [--sig ip:port] [--code robot01] [--rtmp-base rtmp://127.0.0.1:1935/live] [--cmd-timeout 500] [--record-dir /tmp/robot_records] [--drop-video-after ms] [--no-video]\n",
                   argv[0]);
            return 0;
        }
    }

    printf("RobotSim 启动: code=%s sig=%s:%u rtmp_base=%s cmd_timeout=%lldms video=%s\n",
           cfg.code.c_str(), cfg.sig_ip.c_str(), cfg.sig_port,
           cfg.rtmp_base.c_str(), static_cast<long long>(cfg.cmd_timeout_ms),
           cfg.no_video ? "OFF" : "ON");

    RobotSigClient client(cfg);
    client.Start();

    while(g_running.load())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    printf("RobotSim 正在退出...\n");
    client.Stop();
    return 0;
}
