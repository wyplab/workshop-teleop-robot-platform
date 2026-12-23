#include <iostream>
#include "EventLoop.h"
#include "TcpServer.h"

int main()
{
    // 查询 CPU 核心数
    uint32_t count = std::thread::hardware_concurrency();
    // 创建事件循环，创建count个IO线程。】
    // 【每个内部都有一个epoll实例】，并为每一条线程跑TaskScheduler::Start()
    EventLoop loop(count);  
    // new了TcpServer，构造函数里面创建了Acceptor并设置了连接回调
    TcpServer* server = new TcpServer(&loop);
    //bool status = server->Start("192.168.31.30",4836);
    bool status = server->Start("127.0.0.1",1996);
    std::cout << "server start" << std::endl;
    getchar();
    server->Stop();
    std::cout << "server terminate" << std::endl;
    return 0;
}