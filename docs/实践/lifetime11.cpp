// 直接链接 RtmpSession 和 BufferWriter。手动触发同步退订，检查引用寿命。
#include "RtmpSession.h"
#include "RtmpSink.h"
#include "rtmp.h"
#include "BufferWriter.h"
#include <iostream>
#include <stdexcept>
#include <functional>
#include <sys/socket.h>
#include <unistd.h>

void check(bool ok, const char* label) {
    if (!ok) throw std::runtime_error(label);
}
struct Player : RtmpSink {
    uint32_t id;
    int calls=0;
    std::function<void(std::shared_ptr<char>)> onFrame;
    explicit Player(uint32_t n):id(n) {}
    uint32_t GetId() override { return id; }
    bool IsPlayer() override { return true; }
    bool IsPlaying() override { return true; }
    bool SendMediaData(uint8_t, uint64_t, std::shared_ptr<char> data, uint32_t) override {
        ++calls;
        if (onFrame) onFrame(std::move(data));
        return true;
    }
};

int main() {
    RtmpSession session("/live/lifetime");
    auto a=std::make_shared<Player>(1), b=std::make_shared<Player>(2);
    session.AddSink(a);
    session.AddSink(b);
    session.AddSink(std::make_shared<Player>(3));
    check(session.GetClients()==2,"weak entries");
    std::weak_ptr<Player> current=b;
    std::shared_ptr<char> held;
    auto data=std::shared_ptr<char>(new char[4]{'a','b','c','d'},std::default_delete<char[]>());
    std::weak_ptr<char> payload=data;
    a->onFrame=[&](std::shared_ptr<char> p) {
        check(p.get()==data.get(),"A did not share");
    };
    b->onFrame=[&](std::shared_ptr<char> p) {
        check(p.get()==data.get(),"B did not share");
        held=std::move(p);
        check(session.RemoveSink(b)==1,"remove");
        b.reset();
        check(!current.expired() && session.GetClients()==1,"snapshot lifetime");
    };
    session.SendMediaData(RTMP_VIDEO,40,data,4);
    check(current.expired() && a->calls==1,"release after callback");
    session.SendMediaData(RTMP_VIDEO,80,data,4);
    check(a->calls==2 && session.GetClients()==1,"next snapshot");
    data.reset();
    check(!payload.expired(),"retained bytes");
    held.reset();
    check(payload.expired(),"payload release");
    std::cout<<"players 2->1, A calls=2, B released after snapshot, payload released after held.reset PASS\n";

    int fd[2];
    check(socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,fd)==0,"socketpair");
    BufferWriter q(500);
    auto x=std::shared_ptr<char>(new char[1]{'x'},std::default_delete<char[]>());
    std::weak_ptr<char> track=x;
    for (int i=0;i<500;i++) check(q.Append(x,1),"append");
    check(!q.Append(x,1) && q.PendingBytes()==500 && q.Size()==500,"packet bound");
    x.reset();
    check(!track.expired(),"queued");
    // 限制单轮发送量的方式由内核决定，测试不依赖套接字一次写完。
    unsigned received=0;
    while (!q.IsEmpty()) {
        auto before=q.PendingBytes();
        check(q.Send(fd[0])>=0 && q.PendingBytes()<before,"send");
        auto n=before-q.PendingBytes();
        char buf[500];
        check(recv(fd[1],buf,n,MSG_WAITALL)==static_cast<ssize_t>(n),"recv");
        received+=n;
    }
    check(track.expired() && received==500,"dequeued");
    close(fd[0]); close(fd[1]);
    std::cout<<"500 packets share 1 byte, pending=500, rejected #501, drained=500, released PASS\n";
}
