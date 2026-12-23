#include "EpollTaskScheduler.h"
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <iostream>

EpollTaskScheduler::EpollTaskScheduler(int id)
    : TaskScheduler(id)
{
    epollfd_ = ::epoll_create1(EPOLL_CLOEXEC);
    wakeupfd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

    if(epollfd_ >= 0 && wakeupfd_ >= 0)
    {
        struct epoll_event event;
        memset(&event, 0, sizeof(event));
        event.events = EPOLLIN;
        event.data.fd = wakeupfd_;
        ::epoll_ctl(epollfd_, EPOLL_CTL_ADD, wakeupfd_, &event);
    }
    else
    {
        std::cerr << "EpollTaskScheduler init failed: epollfd=" << epollfd_
                  << " wakeupfd=" << wakeupfd_ << std::endl;
    }
}

EpollTaskScheduler::~EpollTaskScheduler()
{
    if(wakeupfd_ >= 0)
    {
        ::close(wakeupfd_);
        wakeupfd_ = -1;
    }
    if(epollfd_ >= 0)
    {
        ::close(epollfd_);
        epollfd_ = -1;
    }
}

void EpollTaskScheduler::Wakeup()
{
    if(wakeupfd_ < 0)
    {
        return;
    }
    uint64_t one = 1;
    ssize_t n = ::write(wakeupfd_, &one, sizeof(one));
    (void)n;
}

void EpollTaskScheduler::UpdateChannel(ChannelPtr channel)
{
    std::lock_guard<std::mutex> lock(mutex_);

    int fd = channel->GetSocket();
    auto iter = channels_.find(fd);

    if(iter != channels_.end())
    {
        if(channel->IsNoneEvent())
        {
            Update(EPOLL_CTL_DEL, channel);
            channels_.erase(iter);
        }
        else
        {
            Update(EPOLL_CTL_MOD, channel);
        }
    }
    else if(!channel->IsNoneEvent())
    {
        channels_.emplace(fd, channel);
        Update(EPOLL_CTL_ADD, channel);
    }
}

void EpollTaskScheduler::RemoveChannel(ChannelPtr &channel)
{
    std::lock_guard<std::mutex> lock(mutex_);

    int fd = channel->GetSocket();
    auto iter = channels_.find(fd);
    if(iter != channels_.end())
    {
        Update(EPOLL_CTL_DEL, channel);
        channels_.erase(iter);
    }
}

bool EpollTaskScheduler::HandleEvent()
{
    struct epoll_event events[512];

    // 有定时器就按最近的到期时间等待，没有就无限等待；
    // 不再用 0 超时跑满整个 CPU 核。
    int timeout = GetPollTimeout();

    int num_events = ::epoll_wait(epollfd_, events, 512, timeout);
    if(num_events < 0)
    {
        if(errno == EINTR)
        {
            return true;
        }
        return false;
    }

    for(int n = 0; n < num_events; n++)
    {
        int fd = events[n].data.fd;

        // 唤醒事件：读掉计数即可
        if(fd == wakeupfd_)
        {
            uint64_t value = 0;
            ssize_t r = ::read(wakeupfd_, &value, sizeof(value));
            (void)r;
            continue;
        }

        // 持有一份 shared_ptr 再回调，避免回调里关闭连接把 Channel 析构掉
        ChannelPtr channel;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto iter = channels_.find(fd);
            if(iter == channels_.end())
            {
                continue;
            }
            channel = iter->second;
        }

        channel->HandleEvent(events[n].events);
    }

    // 处理别的线程投递进来的任务
    RunPendingTasks();
    return true;
}

void EpollTaskScheduler::Update(int operation, ChannelPtr &channel)
{
    struct epoll_event event;
    memset(&event, 0, sizeof(event));

    if(operation != EPOLL_CTL_DEL)
    {
        event.data.fd = channel->GetSocket();
        event.events = channel->GetEvents();
    }

    if(::epoll_ctl(epollfd_, operation, channel->GetSocket(), &event) < 0)
    {
        // EEXIST / ENOENT 属于正常的并发竞争，不打印
        if(errno != EEXIST && errno != ENOENT)
        {
            std::cerr << "epoll_ctl failed op=" << operation
                      << " fd=" << channel->GetSocket()
                      << " errno=" << errno << std::endl;
        }
    }
}
