#include "TaskScheduler.h"
#include <utility>
#include <thread>

TaskScheduler::TaskScheduler(int id)
    : id_(id)
    , is_shutdown_(false)
{
}

TaskScheduler::~TaskScheduler()
{
}

void TaskScheduler::Start()
{
    thread_id_ = std::this_thread::get_id();
    is_running_.store(true);
    is_shutdown_ = false;

    while(!is_shutdown_)
    {
        // 1. 处理到期定时器（心跳检测、超时会话清理等）
        this->timer_queue_.HandleTimerEvent();
        // 2. 处理 IO 事件（内部按最近定时器计算等待时间，不再忙等）
        this->HandleEvent();
    }
    is_running_.store(false);
}

bool TaskScheduler::IsInLoopThread() const
{
    return is_running_.load() && thread_id_ == std::this_thread::get_id();
}

void TaskScheduler::Stop()
{
    is_shutdown_ = true;
    // 唤醒可能正阻塞在 epoll_wait 里的线程，否则最多要等到下一个定时器
    this->Wakeup();
}

TimerId TaskScheduler::AddTimer(const TimerEvent &event, uint32_t mesc)
{
    TimerId timer_id = timer_queue_.AddTimer(event, mesc);
    this->Wakeup();
    return timer_id;
}

void TaskScheduler::RemoveTimer(TimerId timerId)
{
    timer_queue_.RemoveTimer(timerId);
    this->Wakeup();
}

void TaskScheduler::Post(Task task)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_tasks_.push_back(std::move(task));
    }
    this->Wakeup();
}

void TaskScheduler::RunPendingTasks()
{
    std::vector<Task> tasks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks.swap(pending_tasks_);
    }

    for(auto& task : tasks)
    {
        if(task)
        {
            task();
        }
    }
}

int TaskScheduler::GetPollTimeout()
{
    return timer_queue_.TimeUntilNextExpiration();
}
