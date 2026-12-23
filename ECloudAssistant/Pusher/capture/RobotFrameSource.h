#ifndef ROBOTFRAMESOURCE_H
#define ROBOTFRAMESOURCE_H
#include "IVideoFrameSource.h"
#include <deque>
#include <mutex>
#include <cstdint>

// 机器人端帧源。
//
// 用法：机器人侧（相机 / 仿真 / 另一个进程转发过来的原始图像）在任意线程调用
// PushFrame() 把一帧 BGRA 丢进来，推流管理器在自己的采集线程里 CaptureFrame()
// 取最老的一帧去编码。这样"采集"就不再限定为截屏，编码+RTMP 推流这部分代码
// 一行都不用改。
//
// 队列是有界的，满了丢弃最旧的一帧——机器人推流更怕延迟堆积，宁可丢帧也不要
// 越来越长的积压。
class RobotFrameSource : public IVideoFrameSource
{
public:
    explicit RobotFrameSource(quint32 width = 0, quint32 height = 0, size_t maxQueue = 3);
    virtual ~RobotFrameSource();

    // IVideoFrameSource
    virtual bool Init() override;
    virtual bool Close() override;
    virtual bool CaptureFrame(FrameContainer& frame, quint32& width, quint32& height) override;
    virtual quint32 GetWidth() const override;
    virtual quint32 GetHeight() const override;

    // 机器人端调用：送一帧 BGRA 数据进来
    bool PushFrame(const quint8* data, quint32 size, quint32 width, quint32 height);

    // 队列里积压多少帧
    size_t PendingFrames() const;

private:
    struct Frame
    {
        FrameContainer data;
        quint32 width = 0;
        quint32 height = 0;
    };

    mutable std::mutex mutex_;
    std::deque<Frame> queue_;
    size_t max_queue_;
    quint32 width_ = 0;
    quint32 height_ = 0;
    bool closed_ = false;
};

#endif // ROBOTFRAMESOURCE_H
