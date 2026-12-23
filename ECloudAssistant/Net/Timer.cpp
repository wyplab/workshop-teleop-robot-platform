#include "Timer.h"
#include <vector>

TimerId TimerQueue::AddTimer(const TimerEvent& event, uint32_t mesc)
{
    // 间隔为 0 会让调度器陷入忙循环，这里抬到最小 1ms
    if (mesc == 0)
    {
        mesc = 1;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    int64_t time_point = GetTimeNow();
    TimerId timer_id = ++last_timer_id_;

    std::shared_ptr<Timer> timer = std::make_shared<Timer>(event, mesc);
    timer->SetNextTimeOut(time_point);

    timers_.emplace(timer_id, timer);
    events_.emplace(std::make_pair(timer->GetNextTimeOut(), timer_id), timer);
    return timer_id;
}

void TimerQueue::RemoveTimer(TimerId timerId)
{
    std::lock_guard<std::mutex> lock(mutex_);

    auto iter = timers_.find(timerId);
    if (iter != timers_.end())
    {
        events_.erase(std::make_pair(iter->second->GetNextTimeOut(), timerId));
        timers_.erase(iter);
    }
}

void TimerQueue::HandleTimerEvent()
{
    // 先在锁内把已到期的定时器摘出来，解锁后再执行回调。
    // 回调里很可能再次 AddTimer/RemoveTimer（心跳重排就是这种情况），
    // 若持锁调用就会自锁。
    std::vector<std::pair<TimerId, std::shared_ptr<Timer>>> fired;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (timers_.empty())
        {
            return;
        }

        int64_t now = GetTimeNow();
        while (!events_.empty() && events_.begin()->first.first <= now)
        {
            auto iter = events_.begin();
            fired.emplace_back(iter->first.second, iter->second);
            events_.erase(iter);
        }
    }

    for (auto& item : fired)
    {
        bool repeat = item.second->Fire();

        std::lock_guard<std::mutex> lock(mutex_);

        // 回调期间该定时器可能已经被移除
        if (timers_.find(item.first) == timers_.end())
        {
            continue;
        }

        if (repeat)
        {
            // 以"现在"为基准重排，避免回调耗时导致的追帧风暴
            item.second->SetNextTimeOut(GetTimeNow());
            events_.emplace(std::make_pair(item.second->GetNextTimeOut(), item.first), item.second);
        }
        else
        {
            timers_.erase(item.first);
        }
    }
}

int TimerQueue::TimeUntilNextExpiration()
{
    std::lock_guard<std::mutex> lock(mutex_);

    if (events_.empty())
    {
        return -1;
    }

    int64_t diff = events_.begin()->first.first - GetTimeNow();
    if (diff < 0)
    {
        diff = 0;
    }
    return static_cast<int>(diff);
}

int64_t TimerQueue::GetTimeNow()
{
    auto time_point = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(time_point.time_since_epoch()).count();
}
