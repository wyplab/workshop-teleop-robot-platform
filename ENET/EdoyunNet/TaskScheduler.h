#ifndef _TASKSCHEDULER_H_
#define _TASKSCHEDULER_H_
#include <cstdint>
#include <functional>
#include <vector>
#include <mutex>
#include <atomic>
#include <thread>
#include "Timer.h"
#include "Channel.h"

class TaskScheduler
{
public:
    using Task = std::function<void()>;

    TaskScheduler(int id = 1);
    virtual ~TaskScheduler();

    void Start();                       // 启动事件循环（阻塞，跑在独立线程里）
    void Stop();                        // 停止事件循环

    TimerId AddTimer(const TimerEvent& event, uint32_t mesc);
    void RemoveTimer(TimerId timerId);

    // 把任务投递到本调度器所在线程执行（跨线程安全的入口）
    void Post(Task task);
    bool IsInLoopThread() const;
    bool IsRunning() const { return is_running_.load(); }

    // IO 事件管理（派生类实现）
    virtual void UpdateChannel(ChannelPtr channel) {}
    virtual void RemoveChannel(ChannelPtr& channel) {}
    virtual bool HandleEvent() { return false; }
    // 唤醒阻塞中的事件循环（派生类若支持 eventfd 则重写）
    virtual void Wakeup() {}

    inline int GetId() const { return id_; }

protected:
    // 给派生类计算 epoll_wait 的超时时间，-1 表示无限等待
    int GetPollTimeout();
    // 执行所有已投递的任务
    void RunPendingTasks();

private:
    int id_ = 0;
    std::mutex mutex_;
    TimerQueue timer_queue_;
    std::atomic_bool is_shutdown_;
    std::atomic_bool is_running_{false};
    std::thread::id thread_id_{};
    std::vector<Task> pending_tasks_;
};
#endif
