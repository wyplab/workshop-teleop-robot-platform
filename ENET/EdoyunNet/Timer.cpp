#include "Timer.h"
#include <climits>

TimerId TimerQueue::AddTimer(const TimerEvent &event, uint32_t mesc)
{
    // 间隔为 0 的定时器会让事件循环退化成忙等，至少给它 1ms
    if(mesc == 0)
    {
        mesc = 1;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    int64_t time_point = GetTimeNow();
    TimerId timer_id = ++last_timer_id_;

    auto timer = std::make_shared<Timer>(event, mesc);
    timer->SetNextTimeOut(static_cast<uint64_t>(time_point));
    timers_.emplace(timer_id, timer);
    events_.emplace(std::make_pair(timer->GetNextTimeOut(), timer_id), timer);
    return timer_id;
}

void TimerQueue::RemoveTimer(TimerId timerId)
{
    std::lock_guard<std::mutex> lock(mutex_);

    auto iter = timers_.find(timerId);
    if(iter != timers_.end())
    {
        events_.erase(std::make_pair(iter->second->GetNextTimeOut(), timerId));
        timers_.erase(iter);
    }
}

void TimerQueue::HandleTimerEvent()
{
    // 先把到期的定时器整体摘出来，回调在锁外执行，
    // 这样回调里再调用 AddTimer / RemoveTimer 也不会死锁。
    std::vector<std::pair<TimerId, std::shared_ptr<Timer>>> expired;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(events_.empty())
        {
            return;
        }

        int64_t time_point = GetTimeNow();
        while(!events_.empty() && events_.begin()->first.first <= time_point)
        {
            auto iter = events_.begin();
            expired.emplace_back(iter->first.second, iter->second);
            events_.erase(iter);
        }
    }

    if(expired.empty())
    {
        return;
    }

    for(auto& item : expired)
    {
        TimerId timer_id = item.first;
        std::shared_ptr<Timer> timer = item.second;

        bool repeat = timer->event_callback_();

        std::lock_guard<std::mutex> lock(mutex_);
        if(repeat)
        {
            // 以"此刻"为新基准重新排期，避免回调耗时导致补跑一串
            timer->SetNextTimeOut(static_cast<uint64_t>(GetTimeNow()));
            events_.emplace(std::make_pair(timer->GetNextTimeOut(), timer_id), timer);
        }
        else
        {
            timers_.erase(timer_id);
        }
    }
}

int TimerQueue::TimeUntilNextExpiration()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if(events_.empty())
    {
        return -1;
    }

    int64_t now = GetTimeNow();
    int64_t next = events_.begin()->first.first;
    if(next <= now)
    {
        return 0;
    }

    int64_t delta = next - now;
    return (delta > INT_MAX) ? INT_MAX : static_cast<int>(delta);
}

int64_t TimerQueue::GetTimeNow()
{
    auto time_point = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               time_point.time_since_epoch()).count();
}
