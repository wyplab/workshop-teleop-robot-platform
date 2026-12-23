#ifndef RTMPPUSHMANAGER_H
#define RTMPPUSHMANAGER_H
#include <thread>
#include <memory>
#include <atomic>
#include <QObject>
#include "RtmpPublisher.h"
#include "H264Encoder.h"
#include "IVideoFrameSource.h"

class AACEncoder;
class AudioCapture;
class EventLoop;

class RtmpPushManager : public QObject
{
    Q_OBJECT
public:
    virtual ~RtmpPushManager();
    RtmpPushManager();

public:
    // 必须在 Open() 之前调用；不调用则退化为屏幕采集
    void SetVideoSource(std::unique_ptr<IVideoFrameSource> source);

    bool Open(const QString& str);
    bool isClose() const { return isConnect == false; }

protected:
    bool Init();
    void Close();
    void EncodeVideo();
    void EncodeAudio();
    void StopEncoder();
    void StopCapture();
    bool IsKeyFrame(const uint8_t* data, uint32_t size);
    void PushVideo(const quint8* data, quint32 size);
    void PushAudio(const quint8* data, quint32 size);

private:
    // 采集线程会并发读，必须是原子的
    std::atomic<bool> exit_{false};
    std::atomic<bool> isConnect{false};

    EventLoop* loop_ = nullptr;
    std::unique_ptr<AACEncoder> aac_encoder_;
    std::unique_ptr<H264Encoder> h264_encoder_;
    std::shared_ptr<RtmpPublisher> pusher_;
    std::unique_ptr<AudioCapture> audio_Capture_;

    // 采集来源：屏幕截取或机器人端，由 SetVideoSource 决定
    std::unique_ptr<IVideoFrameSource> video_source_;

    std::unique_ptr<std::thread> audioCaptureThread_ = nullptr;
    std::unique_ptr<std::thread> videoCaptureThread_ = nullptr;
};

#endif // RTMPPUSHMANAGER_H
