#ifndef _TIMER_H_
#define _TIMER_H_
#include <map>
#include <unordered_map>
#include <thread>
#include <cstdint>
#include <functional>
#include <chrono>
#include <memory>
#include <mutex>

typedef std::function<bool(void)> TimerEvent;
typedef uint32_t TimerId;

class Timer
{
public:
    Timer(const TimerEvent& event, uint32_t mesc)
        : interval_(mesc)
        , event_callback_(event)
    {}

    ~Timer() {}

    static void Sleep(uint32_t mesc)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(mesc));
    }

    // 以 time_point 为基准向后推一个间隔
    void SetNextTimeOut(int64_t time_point)
    {
        next_timeout_ = time_point + (interval_ > 0 ? interval_ : 1);
    }

    int64_t GetNextTimeOut() const { return next_timeout_; }

    // 回调返回 true 表示需要重复调度
    bool Fire()
    {
        if (event_callback_)
        {
            return event_callback_();
        }
        return false;
    }

private:
    friend class TimerQueue;
    uint32_t interval_ = 0;
    int64_t next_timeout_ = 0;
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

    // 距下一次到期的毫秒数；没有定时器时返回 -1
    int TimeUntilNextExpiration();

protected:
    static int64_t GetTimeNow();

private:
    std::mutex mutex_;
    uint32_t last_timer_id_ = 0;
    std::unordered_map<TimerId, std::shared_ptr<Timer>> timers_;
    std::map<std::pair<int64_t, TimerId>, std::shared_ptr<Timer>> events_;
};

#endif
