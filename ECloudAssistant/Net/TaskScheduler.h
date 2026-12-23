#ifndef _TASKSCHDULER_H_
#define _TASKSCHDULER_H_
#include <cstdint>
#include "Timer.h"
#include "Channel.h"
#include <atomic>
#include <mutex>
#include <vector>
#include <functional>

class TaskScheduler
{
public:
    using Task = std::function<void()>;

    TaskScheduler(int id = 1);
    virtual ~TaskScheduler();

    void Start();
    void Stop();

    TimerId AddTimer(const TimerEvent& event, uint32_t mesc);
    void RemoveTimer(TimerId timerId);

    virtual void UpdateChannel(ChannelPtr channel) {}
    virtual void RemoveChannel(ChannelPtr& channel) {}
    virtual bool HandleEvent() { return false; }

    // 用于唤醒阻塞中的 select/epoll。select 分支靠超时兜底，默认为空实现
    virtual void Wakeup() {}

    // 本次等待应该阻塞多久（毫秒）
    int GetPollTimeout();

    // 从任意线程投递一个闭包，由 IO 线程执行
    void Post(Task task);

    inline int GetId() const { return id_; }

private:
    void RunPendingTasks();

private:
    int id_ = 0;
    TimerQueue timer_queue_;
    std::atomic_bool is_shutdown_;

    std::mutex tasks_mutex_;
    std::vector<Task> pending_tasks_;
};

#endif
