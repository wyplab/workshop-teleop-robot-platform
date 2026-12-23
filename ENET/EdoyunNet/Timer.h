#ifndef _TIMER_H_
#define _TIMER_H_
#include <map>
#include <unordered_map>
#include <vector>
#include <thread>
#include <cstdint>
#include <functional>
#include <chrono>
#include <memory>
#include <mutex>

typedef std::function<bool(void)> TimerEvent;   // 返回 true 表示重复执行
typedef uint32_t TimerId;

class Timer
{
public:
    Timer(const TimerEvent& event, uint32_t mesc)
        : event_callback_(event)
        , interval_(mesc) {}
    ~Timer() {}

    static void Sleep(uint32_t mesc)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(mesc));
    }

private:
    void SetNextTimeOut(uint64_t time_point)
    {
        next_timeout_ = time_point + interval_;
    }

    int64_t GetNextTimeOut() const
    {
        return static_cast<int64_t>(next_timeout_);
    }

private:
    friend class TimerQueue;
    uint32_t interval_ = 0;
    uint64_t next_timeout_ = 0;
    TimerEvent event_callback_ = [] { return false; };
};

class TimerQueue
{
public:
    TimerQueue() {}
    ~TimerQueue() {}

public:
    TimerId AddTimer(const TimerEvent& event, uint32_t mesc);
    void RemoveTimer(TimerId timerId);
    void HandleTimerEvent();

    // 距离下一个定时器到期还有多少毫秒；-1 表示当前没有定时器
    int TimeUntilNextExpiration();

protected:
    int64_t GetTimeNow();

private:
    std::mutex mutex_;
    uint32_t last_timer_id_ = 0;
    // id -> 定时器
    std::unordered_map<TimerId, std::shared_ptr<Timer>> timers_;
    // <到期时间戳, id> -> 定时器，按到期时间有序
    std::map<std::pair<int64_t, TimerId>, std::shared_ptr<Timer>> events_;
};
#endif
