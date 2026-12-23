// 直接编译项目 TaskScheduler.cpp 与 Timer.cpp。仅替代 OS 等待，不连接网络。
#include "../../ENET/EdoyunNet/TaskScheduler.h"
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <stdexcept>

using namespace std::chrono;

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

// 对应 epoll 的“等事件、被唤醒、执行投递任务”。布尔标志允许先通知再等待。
class LabScheduler final : public TaskScheduler {
    std::mutex mutex;
    std::condition_variable changed;
    bool ready = false;
public:
    void Wakeup() override {
        std::lock_guard<std::mutex> lock(mutex);
        ready = true;
        changed.notify_one();
    }
    bool HandleEvent() override {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [this] { return ready; });
        ready = false;
        lock.unlock();
        RunPendingTasks();
        return true;
    }
};

static void threadLifetime() {
    auto owner = std::make_shared<LabScheduler>();
    std::weak_ptr<LabScheduler> observer = owner;
    std::promise<void> ran;
    auto done = ran.get_future();
    std::thread worker(&TaskScheduler::Start, owner.get());
    owner->Post([&ran] { ran.set_value(); });
    done.wait(); // 确认 Start 已进入循环，避免把未启动与正在退出混为一谈
    auto guard = owner;
    owner->Stop();
    worker.join();
    owner.reset();
    check(!observer.expired(), "scheduler lost before cleanup");
    guard.reset();
    check(observer.expired(), "scheduler still owned");
    std::cout << "PASS post -> stop -> join -> guard release\n";
}

// 等到真实 TimerQueue 报告最早项到期，只调用一轮派发。
static void dispatchOneBatch(TimerQueue& q) {
    for (;;) {
        int ms = q.TimeUntilNextExpiration();
        check(ms >= 0, "expected a scheduled event");
        if (ms == 0) break;
        std::this_thread::sleep_for(milliseconds(ms));
    }
    q.HandleTimerEvent();
}

static void timerLifetime() {
    TimerQueue q;
    int calls = 0;
    auto id = q.AddTimer([&] { ++calls; return true; }, 1);
    q.RemoveTimer(id);
    q.RemoveTimer(id);
    q.HandleTimerEvent();
    check(calls == 0 && q.TimeUntilNextExpiration() == -1, "cancel before dispatch");

    auto service = std::make_shared<int>(0);
    std::weak_ptr<int> weak = service;
    q.AddTimer([weak, &calls] {
        ++calls;
        auto self = weak.lock();
        if (!self) return false;
        ++*self;
        return true;
    }, 1);
    dispatchOneBatch(q);
    check(*service == 1, "live callback");
    service.reset();
    dispatchOneBatch(q);
    check(calls == 2 && weak.expired() && q.TimeUntilNextExpiration() == -1,
          "expired callback should stop repeating");
    std::cout << "PASS cancel-before-dispatch and weak expiry\n";

    int count = 0;
    TimerId current = 0;
    current = q.AddTimer([&] {
        ++count;
        q.RemoveTimer(current);
        return count == 1; // 首次既请求取消又要求重复，观察实际优先级
    }, 1);
    dispatchOneBatch(q);
    bool rescheduled = q.TimeUntilNextExpiration() >= 0;
    if (rescheduled) dispatchOneBatch(q);
    check(q.TimeUntilNextExpiration() == -1, "unexpected leftover");
    std::cout << "OBSERVE remove-inside + return true: callbacks=" << count << "\n";
}

int main() {
    threadLifetime();
    timerLifetime();
}
