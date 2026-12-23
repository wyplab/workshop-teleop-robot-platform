#include "TaskScheduler.h"
#include "TcpSocket.h"

TaskScheduler::TaskScheduler(int id)
    : id_(id)
    , is_shutdown_(false)
{
    //初始化网络库，在windows需要手动初始化网络库
    static std::once_flag flag;
    std::call_once(flag, []() {
        WSADATA wsa_data;
        if (WSAStartup(MAKEWORD(2, 2), &wsa_data))
        {
            WSACleanup();
        }
    });
}

TaskScheduler::~TaskScheduler()
{
}

void TaskScheduler::Start()
{
    is_shutdown_ = false;
    while (!is_shutdown_)
    {
        //处理定时事件
        timer_queue_.HandleTimerEvent();
        //处理IO事件（内部按定时器距离计算阻塞时长）
        HandleEvent();
        //执行其他线程投递过来的任务
        RunPendingTasks();
    }
}

void TaskScheduler::Stop()
{
    is_shutdown_ = true;
    Wakeup();
}

TimerId TaskScheduler::AddTimer(const TimerEvent& event, uint32_t mesc)
{
    TimerId id = timer_queue_.AddTimer(event, mesc);
    Wakeup();
    return id;
}

void TaskScheduler::RemoveTimer(TimerId timerId)
{
    timer_queue_.RemoveTimer(timerId);
    Wakeup();
}

int TaskScheduler::GetPollTimeout()
{
    // select 分支没有 eventfd 可以唤醒，用一个较短的超时上限兜底：
    // 既避免 0 超时导致的 100% CPU 空转，又保证 Post 投递的任务最迟 50ms 内被执行。
    const int kMaxWaitMs = 50;

    int ms = timer_queue_.TimeUntilNextExpiration();
    if (ms < 0 || ms > kMaxWaitMs)
    {
        ms = kMaxWaitMs;
    }
    return ms;
}

void TaskScheduler::Post(Task task)
{
    {
        std::lock_guard<std::mutex> lock(tasks_mutex_);
        pending_tasks_.emplace_back(std::move(task));
    }
    Wakeup();
}

void TaskScheduler::RunPendingTasks()
{
    // 在锁外执行，避免任务内部再次 Post 时自锁
    std::vector<Task> tasks;
    {
        std::lock_guard<std::mutex> lock(tasks_mutex_);
        tasks.swap(pending_tasks_);
    }

    for (auto& task : tasks)
    {
        if (task)
        {
            task();
        }
    }
}
