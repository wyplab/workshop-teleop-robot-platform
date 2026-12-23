#ifndef _EPOLLTASKSCHEDULER_H_
#define _EPOLLTASKSCHEDULER_H_
#include <unordered_map>
#include <mutex>
#include "TaskScheduler.h"

class EpollTaskScheduler : public TaskScheduler
{
public:
    EpollTaskScheduler(int id = 0);
    virtual ~EpollTaskScheduler();

    void UpdateChannel(ChannelPtr channel) override;
    void RemoveChannel(ChannelPtr& channel) override;
    bool HandleEvent() override;
    void Wakeup() override;

protected:
    void Update(int operation, ChannelPtr& channel);

private:
    int epollfd_ = -1;
    int wakeupfd_ = -1;      // eventfd，用于跨线程唤醒 epoll_wait
    std::mutex mutex_;
    std::unordered_map<int, ChannelPtr> channels_;
};
#endif
