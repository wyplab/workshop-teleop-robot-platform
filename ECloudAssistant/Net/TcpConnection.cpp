#include "TcpConnection.h"
#include "Channel.h"

TcpConnection::TcpConnection(TaskScheduler* task_schduler, int sockfd)
    : is_closed_(false)
    , task_schduler_(task_schduler)
    , read_buffer_(new BufferReader())
    , write_buffer_(new BufferWriter(500))
    , channel_(new Channel(sockfd))
{
    channel_->SetReadCallback([this]() { this->HandleRead(); });
    channel_->SetWriteCallback([this]() { this->HandleWrite(); });
    channel_->SetCloseCallback([this]() { this->HandleClose(); });
    channel_->SetErrorCallback([this]() { this->HandleError(); });

    //设置套接字属性
    SocketUtil::SetNonBlock(sockfd);
    SocketUtil::SetNoDelay(sockfd);
    SocketUtil::SetSendBufSize(sockfd, 100 * 1024);
    SocketUtil::SetKeepAlive(sockfd);

    channel_->EnableReading();
    task_schduler_->UpdateChannel(channel_);
}

TcpConnection::~TcpConnection()
{
    // 必须先把 channel 从调度器摘掉，否则 select/epoll 的 fd_set
    // 里还留着这个已经关闭的 fd（甚至是被复用给别人的 fd）。
    if (task_schduler_ && channel_)
    {
        task_schduler_->RemoveChannel(channel_);
    }

    int fd = channel_ ? channel_->GetSocket() : -1;
    if (fd != -1)
    {
        ::closesocket(fd);
        channel_->SetEvents(0);
    }
}

void TcpConnection::Send(std::shared_ptr<char> data, uint32_t size)
{
    if (is_closed_)
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_)
        {
            return;
        }
        // 队列满时 Append 返回 false，原实现不检查会静默丢包
        if (!write_buffer_->Append(data, size))
        {
            return;
        }
    }
    this->HandleWrite();
}

void TcpConnection::Send(const char* data, uint32_t size)
{
    if (is_closed_)
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_)
        {
            return;
        }
        if (!write_buffer_->Append(data, size))
        {
            return;
        }
    }
    this->HandleWrite();
}

void TcpConnection::DisConnect()
{
    this->Close();
}

void TcpConnection::HandleRead()
{
    int ret = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_)
        {
            return;
        }
        ret = read_buffer_->Read(channel_->GetSocket());
    }

    if (ret == -1)
    {
        return;   // 暂无数据，不是错误
    }
    if (ret <= 0)
    {
        // 0 = 对端关闭，-2 = 真正的错误
        this->Close();
        return;
    }

    if (readCb_)
    {
        // 回调里可能调用 Send，所以不能持锁
        if (!readCb_(shared_from_this(), *read_buffer_))
        {
            this->Close();
        }
    }
}

void TcpConnection::HandleWrite()
{
    if (is_closed_)
    {
        return;
    }

    int ret = 0;
    bool empty = false;
    bool need_close = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_)
        {
            return;
        }

        ret = write_buffer_->Send(channel_->GetSocket());
        if (ret < 0)
        {
            // 不在持锁状态下关闭连接：Close 里会调 RemoveChannel 和用户回调，
            // 持锁调用会和回调里的 Send 形成死锁。
            need_close = true;
        }
        else
        {
            empty = write_buffer_->IsEmpty();
        }
    }

    if (need_close)
    {
        this->Close();
        return;
    }

    if (empty)
    {
        if (channel_->IsWriting())
        {
            channel_->DisableWriting();
            task_schduler_->UpdateChannel(channel_);
        }
    }
    else if (!channel_->IsWriting())
    {
        channel_->EnableWriting();
        task_schduler_->UpdateChannel(channel_);
    }
}

void TcpConnection::HandleClose()
{
    this->Close();
}

void TcpConnection::HandleError()
{
    this->Close();
}

void TcpConnection::Close()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_)
        {
            return;
        }
        is_closed_ = true;
    }

    // 摘 channel 和回调都在锁外，避免和回调里的 Send/Close 自锁
    if (task_schduler_ && channel_)
    {
        task_schduler_->RemoveChannel(channel_);
    }

    if (closeCb_)
    {
        CloseCallback cb = closeCb_;
        cb(shared_from_this());
    }
    if (disconnectCb_)
    {
        DisConnectCallback cb = disconnectCb_;
        cb(shared_from_this());
    }
}
