#include "EventLoop.h"

EventLoop::EventLoop(uint32_t num_threads)
    : num_threads_(num_threads == 0 || num_threads == static_cast<uint32_t>(-1) ? 1 : num_threads)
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
    if (task_schdulers_.empty())
    {
        return nullptr;
    }
    if (task_schdulers_.size() == 1)
    {
        return task_schdulers_[0];
    }

    // 原实现 index_ 从 1 开始，会永久跳过 0 号调度器；
    // 且先取 at(index_) 再自增，边界上会越界。
    std::shared_ptr<TaskScheduler> scheduler = task_schdulers_[index_ % task_schdulers_.size()];
    index_ = (index_ + 1) % static_cast<uint32_t>(task_schdulers_.size());
    return scheduler;
}

TimerId EventLoop::AddTimer(const TimerEvent& event, uint32_t mesc)
{
    if (!task_schdulers_.empty())
    {
        return task_schdulers_[0]->AddTimer(event, mesc);
    }
    return 0;
}

void EventLoop::RemoveTimer(TimerId timerId)
{
    if (!task_schdulers_.empty())
    {
        task_schdulers_[0]->RemoveTimer(timerId);
    }
}

void EventLoop::UpdateChannel(ChannelPtr channel)
{
    if (!task_schdulers_.empty())
    {
        task_schdulers_[0]->UpdateChannel(channel);
    }
}

void EventLoop::RemoveChannel(ChannelPtr& channel)
{
    if (!task_schdulers_.empty())
    {
        task_schdulers_[0]->RemoveChannel(channel);
    }
}

void EventLoop::Loop()
{
    if (!task_schdulers_.empty())
    {
        return;
    }

    for (uint32_t n = 0; n < num_threads_; n++)
    {
        std::shared_ptr<TaskScheduler> scheduler(new SelectTaskScheduler(static_cast<int>(n)));
        task_schdulers_.push_back(scheduler);

        std::shared_ptr<std::thread> thread(new std::thread(&TaskScheduler::Start, scheduler.get()));
        threads_.push_back(thread);
    }
}

void EventLoop::Quit()
{
    for (auto& scheduler : task_schdulers_)
    {
        scheduler->Stop();
    }
    for (auto& thread : threads_)
    {
        if (thread && thread->joinable())
        {
            thread->join();
        }
    }
    task_schdulers_.clear();
    threads_.clear();
}
