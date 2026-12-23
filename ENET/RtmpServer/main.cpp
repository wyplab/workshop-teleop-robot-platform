#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <chrono>
#include "../EdoyunNet/EventLoop.h"
#include "RtmpServer.h"

namespace
{
    std::atomic<bool> g_running(true);
    void HandleSignal(int) { g_running.store(false); }
}

// 用法：RtmpSvr [bind_ip=0.0.0.0] [port=1935] [--record-dir <dir>] [--record-segment <sec>]
// 环境变量：RTMP_RECORD_DIR、RTMP_RECORD_SEGMENT_SEC 也可配置自动录像目录与分段时长（秒）
int main(int argc, char* argv[])
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    std::string bindIp = "0.0.0.0";
    uint16_t port = 1935;
    std::string recordDir;
    uint32_t recordSegmentSec = 0;
    if (const char* envDir = std::getenv("RTMP_RECORD_DIR"))
    {
        recordDir = envDir;
    }
    if (const char* envSeg = std::getenv("RTMP_RECORD_SEGMENT_SEC"))
    {
        int v = std::atoi(envSeg);
        if (v > 0) recordSegmentSec = static_cast<uint32_t>(v);
    }

    int positional = 0;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--record-dir") == 0 && i + 1 < argc)
        {
            recordDir = argv[++i];
        }
        else if (std::strcmp(argv[i], "--record-segment") == 0 && i + 1 < argc)
        {
            int v = std::atoi(argv[++i]);
            if (v >= 0) recordSegmentSec = static_cast<uint32_t>(v);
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

    EventLoop loop(2);
    auto rtmp_server = RtmpServer::Create(&loop);
    rtmp_server->SetChunkSize(60000);
    if (!recordDir.empty())
    {
        rtmp_server->SetRecordDir(recordDir);
        rtmp_server->SetRecordSegmentSec(recordSegmentSec);
    }
    rtmp_server->SetEventCallback([](std::string type, std::string stream_path) {
        printf("[Event] %s, stream_path=%s\n", type.c_str(), stream_path.c_str());
    });
    if (!rtmp_server->Start(bindIp, port))
    {
        printf("rtmp server failed on %s:%u\n", bindIp.c_str(), port);
        return 1;
    }
    printf("rtmp server listening on %s:%u%s%s",
           bindIp.c_str(),
           port,
           recordDir.empty() ? "" : " record_dir=",
           recordDir.c_str());
    if (!recordDir.empty())
    {
        printf(" segment=%us", recordSegmentSec);
    }
    printf("\n");

    while (g_running.load())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    printf("rtmp server exiting\n");
    return 0;
}
