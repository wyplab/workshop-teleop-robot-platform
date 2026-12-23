// 仅连接本机测试服务。验证顺序占用同一路径和释放后重发，不发媒体。
#include "RtmpPublisher.h"
#include <chrono>
#include <iostream>
#include <thread>
using namespace std::chrono;
int main(int argc,char** argv) {
    if (argc!=2) return 2;
    const int port=std::stoi(argv[1]);
    if (port<1024 || port>65535) return 2;
    const auto url="rtmp://127.0.0.1:"+std::to_string(port)+"/live/lesson10";
    EventLoop loop(1);
    auto open=[&] {
        auto p=RtmpPublisher::Create(&loop);
        p->SetChunkSize(4096);
        if (p->OpenUrl(url,1500)<0) throw std::runtime_error("connect");
        auto until=steady_clock::now()+seconds(3);
        while (p->IsConnected() && !p->IsPublishing() && steady_clock::now()<until)
            std::this_thread::sleep_for(milliseconds(5));
        return p;
    };
    auto a=open();
    if (!a->IsPublishing()) return 3;
    auto b=open();
    if (b->IsConnected() || b->IsPublishing() || !a->IsPublishing()) return 4;
    std::cout<<"A publishing, B disconnected\n";
    b->Close();
    a->Close();
    std::this_thread::sleep_for(milliseconds(300));
    auto c=open();
    if (!c->IsPublishing()) return 5;
    c->Close();
    std::cout<<"C republish PASS\n";
}
