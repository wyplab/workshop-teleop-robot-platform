#include "EventLoop.h"

EventLoop::EventLoop(uint32_t num_threads)
    : num_threads_(num_threads)
    , index_(0)
{
    this->Loop();
}

EventLoop::~EventLoop()
{
    this->Quit();
}

std::shared_ptr<TaskScheduler> EventLoop::GetTaskSchduler()
{
    if(task_schdulers_.empty())
    {
        return nullptr;
    }

    if(task_schdulers_.size() == 1)
    {
        return task_schdulers_.at(0);
    }

    // 轮询：从 0 开始，均匀分到每个线程
    std::shared_ptr<TaskScheduler> scheduler = task_schdulers_.at(index_);
    index_ = (index_ + 1) % static_cast<uint32_t>(task_schdulers_.size());
    return scheduler;
}

std::shared_ptr<TaskScheduler> EventLoop::GetSubScheduler()
{
    if(task_schdulers_.size() <= 1)
    {
        return task_schdulers_.empty() ? nullptr : task_schdulers_.at(0);
    }

    // Scheduler 0 is the Main Reactor. Established connections are assigned
    // only to Scheduler 1..N-1.
    const uint32_t sub_count =
        static_cast<uint32_t>(task_schdulers_.size() - 1);
    const uint32_t selected = 1 + (sub_index_++ % sub_count);
    return task_schdulers_.at(selected);
}

TimerId EventLoop::AddTimer(const TimerEvent &event, uint32_t mesc)
{
    if(task_schdulers_.empty())
    {
        return 0;
    }
    // 定时器统一挂在 0 号调度器上，便于统一到期
    return task_schdulers_[0]->AddTimer(event, mesc);
}

void EventLoop::RemoveTimer(TimerId timerId)
{
    if(!task_schdulers_.empty())
    {
        task_schdulers_[0]->RemoveTimer(timerId);
    }
}

void EventLoop::UpdateChannel(ChannelPtr channel)
{
    if(!task_schdulers_.empty())
    {
        // 监听 fd 固定在 0 号调度器上注册，accept 单线程处理
        task_schdulers_[0]->UpdateChannel(channel);
    }
}

void EventLoop::RemoveChannel(ChannelPtr &channel)
{
    if(!task_schdulers_.empty())
    {
        task_schdulers_[0]->RemoveChannel(channel);
    }
}

void EventLoop::Loop()
{
    if(!task_schdulers_.empty())
    {
        return;
    }

    if(num_threads_ == 0)
    {
        num_threads_ = 1;
    }

    for(uint32_t n = 0; n < num_threads_; n++)
    {
        std::shared_ptr<TaskScheduler> task_schduler_ptr(new EpollTaskScheduler(static_cast<int>(n)));
        task_schdulers_.push_back(task_schduler_ptr);

        std::shared_ptr<std::thread> thread(
            new std::thread(&TaskScheduler::Start, task_schduler_ptr.get()));
        threads_.push_back(thread);
    }
}

void EventLoop::Quit()
{
    for(auto& scheduler : task_schdulers_)
    {
        scheduler->Stop();
    }
    for(auto& thread : threads_)
    {
        if(thread && thread->joinable())
        {
            thread->join();
        }
    }
    task_schdulers_.clear();
    threads_.clear();
}
