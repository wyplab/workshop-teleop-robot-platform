#include "SelectTaskScheduler.h"
#include <forward_list>

SelectTaskScheduler::SelectTaskScheduler(int id)
    :TaskScheduler(id)
{
    FD_ZERO(&fd_read_backup_);
    FD_ZERO(&fd_write_backup_);
    FD_ZERO(&fd_exp_backup_);
}

SelectTaskScheduler::~SelectTaskScheduler()
{
}

void SelectTaskScheduler::UpdateChannel(ChannelPtr channel)
{
    std::lock_guard<std::mutex> lock(mutex_);

    SOCKET socket = channel->GetSocket();

    if (channels_.find(socket) != channels_.end())
    {
        if (channel->IsNoneEvent())
        {
            channels_.erase(socket);
        }
        else
        {
            channels_[socket] = channel;
        }
    }
    else if (!channel->IsNoneEvent())
    {
        channels_.emplace(socket, channel);
    }

    // 任一 change 都要让下一次 select 重建 fd_set
    is_fd_read_reset_ = true;
    is_fd_write_reset_ = true;
    is_fd_exp_reset_ = true;
}

void SelectTaskScheduler::RemoveChannel(ChannelPtr& channel)
{
    std::lock_guard<std::mutex> lock(mutex_);

    SOCKET fd = channel->GetSocket();
    if (channels_.find(fd) != channels_.end())
    {
        channels_.erase(fd);
    }

    is_fd_read_reset_ = true;
    is_fd_write_reset_ = true;
    is_fd_exp_reset_ = true;
}

bool SelectTaskScheduler::HandleEvent()
{
    fd_set fd_read;
    fd_set fd_write;
    fd_set fd_exp;
    FD_ZERO(&fd_read);
    FD_ZERO(&fd_write);
    FD_ZERO(&fd_exp);

    bool need_rebuild = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);

        need_rebuild = is_fd_read_reset_ || is_fd_write_reset_ || is_fd_exp_reset_;
        if (need_rebuild)
        {
            // 三个集合一起重建，maxfd_ 必须无条件重算：
            // 原实现只在 read 标志置位时才重算，只改 exp 时会留下 maxfd_=0，select 直接漏掉全部 fd。
            maxfd_ = 0;

            for (const auto& item : channels_)
            {
                int event = item.second->GetEvents();
                SOCKET fd = item.second->GetSocket();

                if (event & EVENT_IN)
                {
                    FD_SET(fd, &fd_read);
                }
                if (event & EVENT_OUT)
                {
                    FD_SET(fd, &fd_write);
                }
                if (event & EVENT_HUP)
                {
                    FD_SET(fd, &fd_exp);
                }

                if (fd > maxfd_)
                {
                    maxfd_ = fd;
                }
            }

            is_fd_read_reset_ = false;
            is_fd_write_reset_ = false;
            is_fd_exp_reset_ = false;
        }
    }

    if (need_rebuild)
    {
        memcpy(&fd_read_backup_, &fd_read, sizeof(fd_set));
        memcpy(&fd_write_backup_, &fd_write, sizeof(fd_set));
        memcpy(&fd_exp_backup_, &fd_exp, sizeof(fd_set));
    }
    else
    {
        memcpy(&fd_read, &fd_read_backup_, sizeof(fd_set));
        memcpy(&fd_write, &fd_write_backup_, sizeof(fd_set));
        memcpy(&fd_exp, &fd_exp_backup_, sizeof(fd_set));
    }

    // 原实现传 {0,0} 是非阻塞轮询，会打满一个核。
    // 改为按最近定时器计算阻塞时长，并留一个上限保证 Post 的任务能及时被取走。
    int timeout_ms = GetPollTimeout();
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    int ret = select(static_cast<int>(maxfd_) + 1, &fd_read, &fd_write, &fd_exp, &tv);
    if (ret < 0)
    {
        int error = WSAGetLastError();
        if (error == WSAEINTR)
        {
            return true;   // 被信号打断，属于正常情况
        }
        return false;
    }

    if (ret == 0)
    {
        return true;   // 超时，没有事件
    }

    std::forward_list<std::pair<ChannelPtr, int>> event_list;
    {
        std::lock_guard<std::mutex> lock(mutex_);

        for (const auto& item : channels_)
        {
            int events = 0;
            SOCKET socket = item.second->GetSocket();

            if (FD_ISSET(socket, &fd_read))
            {
                events |= EVENT_IN;
            }
            if (FD_ISSET(socket, &fd_write))
            {
                events |= EVENT_OUT;
            }
            if (FD_ISSET(socket, &fd_exp))
            {
                events |= EVENT_HUP;
            }

            if (events != 0)
            {
                event_list.emplace_front(item.second, events);
            }
        }
    }

    // 持有一份 shared_ptr 副本再分发：回调里可能把自己摘掉
    for (auto& item : event_list)
    {
        if (item.first)
        {
            item.first->HandleEvent(item.second);
        }
    }
    return true;
}
