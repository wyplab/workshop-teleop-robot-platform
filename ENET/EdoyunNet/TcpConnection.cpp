#include "TcpConnection.h"
#include <unistd.h>
#include <errno.h>
#include <cstdio>
#include <sys/socket.h>
#include <poll.h>
#include <chrono>
#include <cstring>
#include <future>

TcpConnection::TcpConnection(TaskScheduler *task_schduler, int sockfd)
    : is_closed_(false)
    , task_schduler_(task_schduler)
    , read_buffer_(new BufferReader())
    , write_buffer_(new BufferWriter(500))
    , channel_(new Channel(sockfd))
{
    SocketUtil::SetNonBlock(sockfd);
    SocketUtil::SetNoDelay(sockfd);
    SocketUtil::SetSendBufSize(sockfd, 100 * 1024);
    SocketUtil::SetKeepAlive(sockfd);

}

void TcpConnection::StartReading()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (is_closed_ || channel_->IsReading()) return;
    std::weak_ptr<TcpConnection> weak = shared_from_this();
    channel_->SetReadCallback([weak]() {
        if (auto conn = weak.lock()) conn->HandleRead();
    });
    channel_->SetWriteCallback([weak]() {
        if (auto conn = weak.lock()) conn->HandleWrite();
    });
    channel_->SetCloseCallback([weak]() {
        if (auto conn = weak.lock()) conn->HandleClose();
    });
    channel_->SetErrorCallback([weak]() {
        if (auto conn = weak.lock()) conn->HandleError();
    });
    channel_->EnableReading();
    task_schduler_->UpdateChannel(channel_);
}

TcpConnection::~TcpConnection()
{
    is_closed_ = true;

    if(channel_)
    {
        // 必须先摘出 epoll，否则 epoll 里会留着指向已释放对象的 fd
        if(task_schduler_)
        {
            task_schduler_->RemoveChannel(channel_);
        }

        int fd = channel_->GetSocket();
        if(fd > 0)
        {
            ::close(fd);
        }
        channel_.reset();
    }
}

void TcpConnection::Send(std::shared_ptr<char> data, uint32_t size)
{
    auto self = shared_from_this();
    if(!task_schduler_ || !task_schduler_->IsRunning() ||
       task_schduler_->IsInLoopThread())
    {
        SendInLoop(std::move(data), size);
        return;
    }

    auto queued_data = std::move(data);
    task_schduler_->Post([self, queued_data, size]() mutable {
        self->SendInLoop(std::move(queued_data), size);
    });
}

void TcpConnection::SendInLoop(std::shared_ptr<char> data, uint32_t size)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(is_closed_)
        {
            return;
        }
        if(!write_buffer_->Append(data, size))
        {
            // 写队列已满：丢弃，避免无界增长拖垮进程
            return;
        }
    }
    this->HandleWrite();
}

void TcpConnection::Send(const char *data, uint32_t size)
{
    auto copy = std::shared_ptr<char>(new char[size], std::default_delete<char[]>());
    std::memcpy(copy.get(), data, size);
    Send(std::move(copy), size);
}

void TcpConnection::SendInLoop(const char *data, uint32_t size)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(is_closed_)
        {
            return;
        }
        if(!write_buffer_->Append(data, size))
        {
            return;
        }
    }
    this->HandleWrite();
}

bool TcpConnection::SendStream(std::shared_ptr<char> data, uint32_t size)
{
    auto self = shared_from_this();
    if(!task_schduler_ || !task_schduler_->IsRunning() ||
       task_schduler_->IsInLoopThread())
    {
        return SendStreamInLoop(std::move(data), size);
    }

    auto result = std::make_shared<std::promise<bool>>();
    auto future = result->get_future();
    auto queued_data = std::move(data);
    task_schduler_->Post([self, queued_data, size, result]() mutable {
        result->set_value(self->SendStreamInLoop(std::move(queued_data), size));
    });
    return future.get();
}

bool TcpConnection::SendStreamInLoop(std::shared_ptr<char> data, uint32_t size)
{
    constexpr uint64_t limit = 8u * 1024 * 1024;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_) return false;
        const auto pending = write_buffer_->PendingBytes();
        const auto age = write_buffer_->AgeMs();
        if (pending + size > limit || age > 2000 || !write_buffer_->Append(data, size)) {
            std::fprintf(stderr, "{\"event\":\"slow_consumer\",\"fd\":%d,\"pending_bytes\":%llu,\"queue_ms\":%lld,\"packets\":%u}\n",
                channel_->GetSocket(), (unsigned long long)pending, (long long)age, write_buffer_->Size());
            // Wake the owning reactor; never re-enter session callbacks under mutex_.
            ::shutdown(channel_->GetSocket(), SHUT_RDWR);
            return false;
        }
    }
    HandleWrite();
    return !is_closed_;
}

bool TcpConnection::SendAndFlush(std::shared_ptr<char> data, uint32_t size, int timeoutMs)
{
    auto self = shared_from_this();
    if(!task_schduler_ || !task_schduler_->IsRunning() ||
       task_schduler_->IsInLoopThread())
    {
        return SendAndFlushInLoop(std::move(data), size, timeoutMs);
    }

    // Preserve the synchronous API result while ensuring the actual socket
    // operation still runs on the owner Reactor.
    auto result = std::make_shared<std::promise<bool>>();
    auto future = result->get_future();
    auto queued_data = std::move(data);
    task_schduler_->Post([self, queued_data, size, timeoutMs, result]() mutable {
        result->set_value(self->SendAndFlushInLoop(std::move(queued_data), size, timeoutMs));
    });
    return future.get();
}

bool TcpConnection::SendAndFlushInLoop(std::shared_ptr<char> data, uint32_t size, int timeoutMs)
{
    // The publisher uses this on a nonblocking socket. A frame is sent only once
    // the entire RTMP message has left the application queue.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::unique_lock<std::mutex> lock(mutex_);
    if (is_closed_ || !write_buffer_->Append(data, size)) return false;
    for (;;) {
        if (is_closed_ || write_buffer_->Send(channel_->GetSocket()) < 0) return false;
        if (write_buffer_->IsEmpty()) return true;
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (remaining <= 0) return false;
        pollfd event{channel_->GetSocket(), POLLOUT, 0};
        lock.unlock();
        int ready = poll(&event, 1, static_cast<int>(remaining));
        lock.lock();
        if (ready == 0 || (ready < 0 && errno != EINTR)) return false;
    }
}

void TcpConnection::DisConnect()
{
    if(task_schduler_ && task_schduler_->IsRunning() &&
       !task_schduler_->IsInLoopThread())
    {
        auto self = shared_from_this();
        task_schduler_->Post([self]() {
            self->Close();
        });
        return;
    }

    // Close 内部自己加锁，这里不要再持锁
    this->Close();
}

void TcpConnection::HandleRead()
{
    int ret = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(is_closed_)
        {
            return;
        }
        ret = read_buffer_->Read(channel_->GetSocket());
    }

    // -1：本轮没有数据，正常
    if(ret == -1)
    {
        return;
    }

    // 0：对端关闭；-2：出错或缓冲已满
    if(ret <= 0)
    {
        this->Close();
        return;
    }

    if(readCb_)
    {
        bool ok = readCb_(shared_from_this(), *read_buffer_);
        if(!ok)
        {
            this->Close();
        }
    }
}

void TcpConnection::HandleWrite()
{
    bool need_close = false;
    bool events_changed = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(is_closed_)
        {
            return;
        }

        int ret = write_buffer_->Send(channel_->GetSocket());
        if(ret < 0)
        {
            // 真正的写错误（EPIPE 等），不能在持锁状态下 Close
            need_close = true;
        }
        else if(write_buffer_->IsEmpty())
        {
            if(channel_->IsWriting())
            {
                channel_->DisableWriting();
                events_changed = true;
            }
        }
        else if(!channel_->IsWriting())
        {
            // 还有数据没发完，注册 EPOLLOUT 等可写事件
            channel_->EnableWriting();
            events_changed = true;
        }
    }

    if(need_close)
    {
        this->Close();
        return;
    }

    if(events_changed)
    {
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
        if(is_closed_)
        {
            return;
        }
        is_closed_ = true;
    }

    // 从 epoll 摘除，避免后续事件落到已关闭的连接上
    if(task_schduler_ && channel_)
    {
        task_schduler_->RemoveChannel(channel_);
    }

    if(closeCb_)
    {
        closeCb_(shared_from_this());
    }
    if(disconnectCb_)
    {
        disconnectCb_(shared_from_this());
    }
}
