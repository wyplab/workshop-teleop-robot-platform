#ifndef AVPLAYER_H
#define AVPLAYER_H
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <QString>
#include <QTimer>
#include "OpenGLRender.h"
#include "PlaybackHealth.h"
#include "AudioRender.h"
#include "AVDEMuxer.h"

class EventLoop;
class SigConnection;
class TeleopController;
struct RobotState_Body;
struct RecordCtrl_Body;

// HUD 展示用的遥操作综合状态快照
struct TeleopHudSnapshot
{
    bool     connected = false;
    bool     teleop_mode = true;
    bool     paused = false;
    bool     telemetry_received = false;
    bool     is_controller = false;
    bool     estop = false;
    uint8_t  estop_reason = 0;
    uint32_t last_seq = 0;
    int64_t  rtt_ms = -1;
    float    actual_linear = 0.0f;
    float    actual_angular = 0.0f;
    float    pan_deg = 0.0f;
    float    tilt_deg = 0.0f;
    double   tx_hz = 0.0;
    double   max_jitter_ms = 0.0;
    bool     gamepad_connected = false;
    bool     gimbal_locked = false;
    bool     video_lost = false;
    double   live_lag_ms = 0.0;
    uint64_t live_dropped_frames = 0;
    bool     is_recording = false;
    QString  record_file;
    bool     remote_recording = false;
    QString  remote_record_detail;
    bool     is_playback = false;
    bool     playback_paused = false;
    double   playback_pos_sec = 0.0;
    double   playback_dur_sec = 0.0;
    double   playback_speed = 1.0;
    int      segment_count = 0;
    int      current_segment = 0;
    QString  playback_source;
    QString  self_code;
    QString  target_code;
};
Q_DECLARE_METATYPE(TeleopHudSnapshot)

class AVPlayer : public OpenGLRender, public AudioRender
{
    Q_OBJECT
public:
    ~AVPlayer();
    explicit AVPlayer(EventLoop* loop, QWidget* parent = nullptr);
    bool Connect(QString ip, uint16_t port, QString code, QString selfCode = QString());
    // 主动断开当前控制连接与媒体流（含安全封口本地录像）
    void Disconnect();
    // 向信令服务器查询当前在线可控制设备列表
    void RequestDeviceList();

    // 不经过信令服务器，直接打开一个流地址（rtmp/http 或本地文件/.idx）。
    // 用于单独调拉流渲染链路或回放已录制的 FLV/MP4/分段索引录像。
    bool OpenUrl(const QString& url);

    // 本地录像回放控制：Seek（按时间点定位关键帧）、倍速（0.25x~4.0x）、暂停/继续
    void Seek(double targetSec);
    void SeekRelative(double deltaSec);
    void SetPlaybackSpeed(double speed);
    double GetPlaybackSpeed() const { return playback_speed_.load(); }
    void SetPlaybackPaused(bool paused);
    void TogglePlaybackPaused();

    // 客户端免转码录像（可在流启动前预设，也可在播流中按 F8 动态启停）
    bool StartRecording(const QString& filePath);
    void StopRecording();
    bool IsRecording() const;

    // 远端信令录像控制（向 SigServer 下发 RECORD_CTRL 触发机器人端录像，F10 切换）
    bool StartRemoteRecording(const QString& tag = QString());
    bool StopRemoteRecording();
    bool IsRemoteRecording() const;

    // 自动化验证钩子：在实时渲染线程注入人工延迟以触发落后丢帧策略
    void SetSimRenderLagMs(int ms) { sim_render_lag_ms_.store(ms > 0 ? ms : 0); }

    TeleopController* GetTeleopController() { return teleop_.get(); }
    TeleopHudSnapshot GetHudSnapshot() const;

signals:
    void sig_repaint();
    void sig_hudUpdated(const TeleopHudSnapshot& snap);
    void sig_deviceListUpdated(const QStringList& devices);
    void sig_clicked();
    void sig_doubleClicked();

protected:
    void audioPlay();
    void videoPlay();
    void Init();
    void StopMedia();
    void Close();

    virtual void resizeEvent(QResizeEvent* event) override;
    virtual void focusOutEvent(QFocusEvent* event) override;
    virtual void wheelEvent(QWheelEvent* event) override;
    virtual void mouseMoveEvent(QMouseEvent* event) override;
    virtual void mousePressEvent(QMouseEvent* event) override;
    virtual void mouseDoubleClickEvent(QMouseEvent* event) override;
    virtual void mouseReleaseEvent(QMouseEvent* event) override;
    virtual void keyPressEvent(QKeyEvent* event) override;
    virtual void keyReleaseEvent(QKeyEvent* event) override;

private:
    void HandleStopStream();
    bool HandleStartStream(const QString& streamAddr);
    void HandleRobotState(const RobotState_Body& st);
    void HandleRecordStatus(const RecordCtrl_Body& st);
    void PublishHudUpdate();

private:
    // 播放线程和 UI 线程都会读写，必须是原子的
    std::atomic<bool> stop_{false};
    std::atomic<bool> teleop_mode_{true};
    EventLoop* loop_;
    AVContext* avContext_ = nullptr;
    std::shared_ptr<SigConnection> sig_conn_;
    std::unique_ptr<TeleopController> teleop_;
    std::unique_ptr<AVDEMuxer> avDEMuxer_ = nullptr;
    std::unique_ptr<std::thread> audioThread_ = nullptr;
    std::unique_ptr<std::thread> videoThread_ = nullptr;

    mutable std::mutex hud_mutex_;
    TeleopHudSnapshot hud_;
    QTimer* hudTimer_ = nullptr;
    int64_t last_log_ms_ = 0;
    int64_t connect_steady_ms_ = 0;
    uint32_t last_rtt_seq_ = 0;
    int64_t last_valid_rtt_ms_ = -1;
    std::atomic<bool> playback_paused_{false};
    std::atomic<double> playback_speed_{1.0};
    std::atomic<int64_t> last_video_frame_ms_{0};
    std::atomic<bool> video_ever_received_{false};
    std::atomic<bool> video_lost_estop_sent_{false};
    std::atomic<int64_t> live_lag_ms_x10_{0};
    std::atomic<uint64_t> live_dropped_frames_{0};
    std::atomic<int> sim_render_lag_ms_{0};
    QString pending_record_path_;
    std::mutex frameMutex_;
    AVFramePtr pendingFrame_;
    QString retryUrl_;
    PlaybackHealth playbackHealth_;
    void RetryLive();
    bool retryBusy_=false;
};
#endif // AVPLAYER_H
