#ifndef IVIDEOFRAMESOURCE_H
#define IVIDEOFRAMESOURCE_H
#include <QtGlobal>
#include <vector>

// 一帧原始像素(BGRA/RGBA)，交给 H264Encoder 之前统一用这个类型
using FrameContainer = std::vector<quint8>;

// 视频帧源抽象。
// 原来 RtmpPushManager 直接 new GDIScreenCapture()，采集方式被写死成"截屏"，
// 机器人端无从接入。抽出这层接口之后，编码和推流链路与采集方式无关：
//   - GDIScreenCapture  → 屏幕采集（原有用法）
//   - RobotFrameSource  → 机器人端/外部喂帧
// 新增采集方式只需再实现一次这个接口。
class IVideoFrameSource
{
public:
    virtual ~IVideoFrameSource() {}

    virtual bool Init() = 0;
    virtual bool Close() = 0;

    // 取一帧。返回 false 表示当前没有可用帧。
    virtual bool CaptureFrame(FrameContainer& frame, quint32& width, quint32& height) = 0;

    virtual quint32 GetWidth() const = 0;
    virtual quint32 GetHeight() const = 0;
};

#endif // IVIDEOFRAMESOURCE_H
