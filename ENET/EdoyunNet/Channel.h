#ifndef _CHANNEL_H_
#define _CHANNEL_H_
#include <functional>
#include <memory>

// epoll 事件的应用层副本
// 注意：这些值必须与 <sys/epoll.h> 中的 EPOLL* 常量一致，
// 因为 events_ 会被原样传给 epoll_ctl。
enum EventType
{
    EVENT_NONE   = 0,
    EVENT_IN     = 1,     // EPOLLIN
    EVENT_PRI    = 2,     // EPOLLPRI
    EVENT_OUT    = 4,     // EPOLLOUT
    EVENT_ERR    = 8,     // EPOLLERR
    EVENT_HUP    = 16,    // EPOLLHUP
};

class Channel
{
public:
    typedef std::function<void()> EventCallback;

    explicit Channel(int sockfd)
        : sockfd_(sockfd) {}

    ~Channel() {}

    inline void SetReadCallback(const EventCallback& cb)  { read_callback_ = cb; }
    inline void SetWriteCallback(const EventCallback& cb) { write_callback_ = cb; }
    inline void SetCloseCallback(const EventCallback& cb) { close_callback_ = cb; }
    inline void SetErrorCallback(const EventCallback& cb) { error_callback_ = cb; }

    inline int GetSocket() const { return sockfd_; }

    inline int  GetEvents() const { return events_; }
    inline void SetEvents(int events) { events_ = events; }

    inline void EnableReading()  { events_ |= EVENT_IN; }
    inline void EnableWriting()  { events_ |= EVENT_OUT; }
    inline void DisableReading() { events_ &= ~EVENT_IN; }
    inline void DisableWriting() { events_ &= ~EVENT_OUT; }

    inline bool IsNoneEvent() const { return events_ == EVENT_NONE; }
    inline bool IsWriting()   const { return (events_ & EVENT_OUT) != 0; }
    inline bool IsReading()   const { return (events_ & EVENT_IN) != 0; }

    void HandleEvent(int events)
    {
        // 先拷贝回调再执行：回调里可能关闭连接、释放本对象持有的资源
        if(events & (EVENT_PRI | EVENT_IN))
        {
            EventCallback cb = read_callback_;
            cb();
        }

        if(events & EVENT_OUT)
        {
            EventCallback cb = write_callback_;
            cb();
        }

        if(events & EVENT_HUP)
        {
            EventCallback cb = close_callback_;
            cb();
            return;
        }

        if(events & EVENT_ERR)
        {
            EventCallback cb = error_callback_;
            cb();
        }
    }

private:
    EventCallback read_callback_  = [] {};
    EventCallback write_callback_ = [] {};
    EventCallback close_callback_ = [] {};
    EventCallback error_callback_ = [] {};
    int sockfd_ = 0;
    int events_ = 0;
};

typedef std::shared_ptr<Channel> ChannelPtr;
#endif
