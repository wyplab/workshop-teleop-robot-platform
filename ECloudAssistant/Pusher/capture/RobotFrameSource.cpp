#include "RobotFrameSource.h"
#include <cstring>

RobotFrameSource::RobotFrameSource(quint32 width, quint32 height, size_t maxQueue)
    : max_queue_(maxQueue == 0 ? 1 : maxQueue)
    , width_(width)
    , height_(height)
{
}

RobotFrameSource::~RobotFrameSource()
{
    Close();
}

bool RobotFrameSource::Init()
{
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = false;
    queue_.clear();
    return true;
}

bool RobotFrameSource::Close()
{
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    queue_.clear();
    return true;
}

bool RobotFrameSource::PushFrame(const quint8* data, quint32 size, quint32 width, quint32 height)
{
    if (data == nullptr || size == 0)
    {
        return false;
    }

    Frame frame;
    frame.data.assign(data, data + size);
    frame.width = width;
    frame.height = height;

    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_)
    {
        return false;
    }

    width_ = width;
    height_ = height;

    // 有界队列，满了丢最旧的，避免延迟越积越大
    while (queue_.size() >= max_queue_)
    {
        queue_.pop_front();
    }
    queue_.emplace_back(std::move(frame));
    return true;
}

bool RobotFrameSource::CaptureFrame(FrameContainer& frame, quint32& width, quint32& height)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (queue_.empty())
    {
        return false;
    }

    Frame front = std::move(queue_.front());
    queue_.pop_front();

    frame = std::move(front.data);
    width = front.width;
    height = front.height;
    return true;
}

quint32 RobotFrameSource::GetWidth() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return width_;
}

quint32 RobotFrameSource::GetHeight() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return height_;
}

size_t RobotFrameSource::PendingFrames() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}
