#ifndef _ROBOT_CAMERA_PUSHER_H_
#define _ROBOT_CAMERA_PUSHER_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "SimRobot.h"

struct AVFrame;

// 机器人端摄像头推流器：
// 1. FFmpeg 将真实相机或仿真画面编码为 H.264 并经 RTMP 推流；
// 2. 检测推流异常/中断（stream_lost_），供安全看门狗触发 ESTOP_VIDEO_LOST；
// 3. 支持通过信令 RECORD_CTRL 在机器人侧同步免转码录盘（关键帧对齐、时间戳归零）。
class RobotCameraPusher
{
public:
    using SnapshotProvider = std::function<SimRobot::Snapshot()>;

    using FrameProvider = std::function<bool(AVFrame&)>;
    RobotCameraPusher(int width, int height, int fps, SnapshotProvider provider,
                      FrameProvider cameraFrame, std::shared_ptr<const WorkshopWorld> world);
    ~RobotCameraPusher();

    bool Start(const std::string& rtmpUrl);
    void Stop();
    bool IsRunning() const { return running_.load(); }
    bool IsStreamLost() const { return stream_lost_.load(); }
    void SimulateStreamDrop(bool drop) { force_drop_.store(drop); }
    int64_t LastFrameSentMs() const { return last_frame_sent_ms_.load(); }
    uint64_t PushedFrames() const { return pushed_frames_.load(); }

    // 响应信令 RECORD_CTRL 的机器人侧无转码录像开关
    bool StartLocalRecord(const std::string& filePath);
    void StopLocalRecord();
    bool IsLocalRecording() const;
    std::string LocalRecordPath() const;
    uint64_t LocalRecordFrames() const { return rec_frames_.load(); }

private:
    void PushLoop(std::string url);
    int width_;
    int height_;
    int fps_;
    SnapshotProvider provider_;
    FrameProvider camera_frame_;
    std::shared_ptr<const WorkshopWorld> world_;
    std::atomic<int64_t> last_frame_sent_ms_{0};

    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> stream_lost_{false};
    std::atomic<bool> force_drop_{false};
    std::atomic<uint64_t> pushed_frames_{0};
    std::unique_ptr<std::thread> thread_;

    mutable std::mutex rec_mutex_;
    bool rec_want_active_ = false;
    std::string rec_target_path_;
    std::atomic<bool> rec_active_{false};
    std::atomic<uint64_t> rec_frames_{0};
};

#endif
