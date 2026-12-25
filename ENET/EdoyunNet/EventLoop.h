#ifndef _EVENTLOOP_H_
#define _EVENTLOOP_H_
#include <memory>
#include <thread>
#include <vector>
#include "EpollTaskScheduler.h"

class EventLoop
{
public:
    // 构造函数：指定工作线程数
    EventLoop(uint32_t num_threads = 1);
    ~EventLoop();
    // 禁用拷贝构造和赋值
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator = (const EventLoop&) = delete;

    // 核心接口
    std::shared_ptr<TaskScheduler> GetTaskSchduler();
    std::shared_ptr<TaskScheduler> GetSubScheduler();
    TimerId AddTimer(const TimerEvent& event, uint32_t mesc);
    void RemoveTimer(TimerId timerId);
    void UpdateChannel(ChannelPtr channel);
    void RemoveChannel(ChannelPtr& channel);
    void Loop();   // 初始化工作线程和 TaskScheduler
    void Quit();   // 停止事件循环，回收线程

private:
    uint32_t num_threads_ = 1;
    uint32_t index_ = 0;        // 轮询获取 TaskScheduler 的索引
    uint32_t sub_index_ = 0;    // 轮询 Sub-Reactor，永远不选择 0 号
    std::vector<std::shared_ptr<TaskScheduler>> task_schdulers_;
    std::vector<std::shared_ptr<std::thread>> threads_;
};
#endif
