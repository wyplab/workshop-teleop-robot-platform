#include "TcpSocket.h"
#include "AVPlayer.h"
#include "EventLoop.h"
#include "SigConnection.h"
#include "TeleopController.h"
#include <QWheelEvent>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QFocusEvent>
#include <QMetaObject>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QDebug>
#include <algorithm>
#include <chrono>
#include <cmath>
#include "../../../common/teleop_protocol.h"

//注册信号
Q_DECLARE_METATYPE(AVFramePtr)

namespace
{
    const char* EstopReasonText(uint8_t reason)
    {
        switch (reason)
        {
        case ESTOP_NONE:       return "NONE";
        case ESTOP_OPERATOR:   return "OPERATOR";
        case ESTOP_CTRL_LOST:  return "CTRL_LOST";
        case ESTOP_TIMEOUT:    return "TIMEOUT";
        case ESTOP_VIDEO_LOST: return "VIDEO_LOST";
        default:               return "UNKNOWN";
        }
    }
}

AVPlayer::~AVPlayer()
{
    Close();
}

AVPlayer::AVPlayer(EventLoop* loop, QWidget* parent)
    : OpenGLRender(parent)
    , loop_(loop)
{
    setFocusPolicy(Qt::StrongFocus);
    setFocus();
    //设置窗口属性
    if (parentWidget())
    {
        this->resize(parentWidget()->size());
    }
    //设置无边框
    this->setWindowFlags(Qt::FramelessWindowHint);
    //背景颜色
    this->setAttribute(Qt::WA_StyledBackground);
    Init();
}

void AVPlayer::Init()
{
    //准备一个音频上下文
    avContext_ = new AVContext();
    //创建这个解封装器
    avDEMuxer_.reset(new AVDEMuxer(avContext_));
    //初始化这个音频播放器
    this->InitAudio(2, 44100, 16);
    //绑定信号与槽 去播放视频
    connect(this,&AVPlayer::sig_repaint,this,[this]{
        AVFramePtr frame;
        { std::lock_guard<std::mutex> l(frameMutex_); frame.swap(pendingFrame_); }
        if(frame && !stop_ && isValid()) Repaint(std::move(frame));
    },Qt::QueuedConnection);
    connect(this,&OpenGLRender::videoDrawn,this,[this]{
        auto now=SigConnection::SteadyNowMs();
        if (playbackHealth_.state==PlaybackHealth::Failed && sig_conn_ &&
            avContext_ && !avContext_->live_stream_ended.load()) playbackHealth_.begin(now);
        if(playbackHealth_.drawn(now)) {
            if(video_lost_estop_sent_.exchange(false)) {
                std::lock_guard<std::mutex> lock(hud_mutex_);
                hud_.video_lost=false; // HUD only: never release a stop or reapply control.
            }
            qInfo().noquote()<<QString("{\"event\":\"first_draw\",\"ms\":%1}").arg(now-playbackHealth_.start);
        }
    });

    // 200ms 周期刷新 HUD（即使尚未收到遥测，也能展示发包频率、模式与连接状态）
    hudTimer_ = new QTimer(this);
    connect(hudTimer_, &QTimer::timeout, this, &AVPlayer::PublishHudUpdate);
    hudTimer_->start(200);
}

void AVPlayer::StopMedia()
{
    stop_ = true;
    playbackHealth_.state=PlaybackHealth::Idle;

    // 线程对象在 HandleStartStream 之前是 nullptr，
    // 原实现直接 audioThread_->joinable() 会空指针崩溃。
    if (audioThread_ && audioThread_->joinable())
    {
        audioThread_->join();
    }
    audioThread_.reset();

    if (videoThread_ && videoThread_->joinable())
    {
        videoThread_->join();
    }
    videoThread_.reset();
    { std::lock_guard<std::mutex> l(frameMutex_); pendingFrame_.reset(); }
    clearVideo();

    if (avDEMuxer_)
    {
        avDEMuxer_.reset();
    }
    if (avContext_)
    {
        avContext_->video_queue_.clear();
        avContext_->audio_queue_.clear();
    }
}

void AVPlayer::Close()
{
    // 先停 50Hz 遥操作线程并 join，再断信令连接，避免线程持有悬空引用
    if (teleop_)
    {
        teleop_->Stop();
        teleop_.reset();
    }

    if (sig_conn_)
    {
        sig_conn_->SetStopStreamCallBack([]() {});
        sig_conn_->SetStartStreamCallBack([](const QString&) { return false; });
        sig_conn_->SetRobotStateCallBack(nullptr);
        sig_conn_->SetRecordStatusCallBack(nullptr);
        sig_conn_->SetDeviceListCallBack(nullptr);
        sig_conn_->SetDisconnectCallBack(nullptr);
        if (!sig_conn_->IsClosed())
        {
            sig_conn_->DisConnect();
        }
        sig_conn_.reset();
    }

    StopMedia();
}

void AVPlayer::Disconnect()
{
    retryUrl_.clear();
    playbackHealth_.reset();
    if (teleop_)
    {
        teleop_->Stop();
        teleop_.reset();
    }
    if (sig_conn_)
    {
        // 先解除回调再断开，防止旧连接的异步断开事件干扰切换后的新设备
        sig_conn_->SetStopStreamCallBack([]() {});
        sig_conn_->SetStartStreamCallBack([](const QString&) { return false; });
        sig_conn_->SetRobotStateCallBack(nullptr);
        sig_conn_->SetRecordStatusCallBack(nullptr);
        sig_conn_->SetDeviceListCallBack(nullptr);
        sig_conn_->SetDisconnectCallBack(nullptr);
        if (!sig_conn_->IsClosed())
        {
            sig_conn_->DisConnect();
        }
        sig_conn_.reset();
    }
    StopMedia();
    video_ever_received_.store(false);
    video_lost_estop_sent_.store(false);
    last_video_frame_ms_.store(0);
    live_lag_ms_x10_.store(0);
    live_dropped_frames_.store(0);
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        pending_record_path_.clear();
        hud_ = TeleopHudSnapshot{};
    }
    PublishHudUpdate();
}

void AVPlayer::RequestDeviceList()
{
    if (sig_conn_ && !sig_conn_->IsClosed())
    {
        sig_conn_->SendListDevices();
    }
}

bool AVPlayer::Connect(QString ip, uint16_t port, QString code, QString selfCode)
{
    // 如果之前已有连接或媒体流，先彻底安全回收（含封口本地录像）
    Disconnect();

    TcpSocket tcp_socket;
    if (tcp_socket.Create() == -1)
    {
        qDebug() << "创建套接字失败";
        return false;
    }

    if (!tcp_socket.Connect(ip.toStdString(), port))
    {
        qDebug() << "连接信令服务器失败:" << ip << port;
        return false;
    }
    qDebug() << "连接信令服务器成功:" << ip << port << "target=" << code;

    // 把 fd 的所有权交给 SigConnection。
    // 原实现传的是栈上 TcpSocket 的 fd，函数返回时 TcpSocket 析构会把 fd 关掉，
    // SigConnection 拿到的其实是个已关闭的套接字。
    int fd = tcp_socket.Release();

    // autoJoin=false：先装好回调再 Start()，避免本机回环下首包先于回调注册到达
    sig_conn_.reset(new SigConnection(
        loop_->GetTaskSchduler().get(), fd, code, SigConnection::CONTROLLING, false, selfCode));

    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        connect_steady_ms_ = SigConnection::SteadyNowMs();
        last_log_ms_ = 0;
        last_rtt_seq_ = 0;
        last_valid_rtt_ms_ = -1;
        hud_ = TeleopHudSnapshot{};
        hud_.connected = true;
        hud_.teleop_mode = teleop_mode_.load();
        hud_.self_code = sig_conn_->GetSelfCode();
        hud_.target_code = code;
    }

    sig_conn_->SetStopStreamCallBack([this]() {
        QMetaObject::invokeMethod(this, [this]() {
            this->HandleStopStream();
        }, Qt::QueuedConnection);
    });
    sig_conn_->SetStartStreamCallBack([this](const QString& streamAddr) {
        QMetaObject::invokeMethod(this, [this, streamAddr]() {
            this->HandleStartStream(streamAddr);
        }, Qt::QueuedConnection);
        return true;
    });
    sig_conn_->SetRobotStateCallBack([this](const RobotState_body& st) {
        this->HandleRobotState(st);
    });
    sig_conn_->SetRecordStatusCallBack([this](const RecordCtrl_body& st) {
        this->HandleRecordStatus(st);
    });
    sig_conn_->SetDeviceListCallBack([this](const QStringList& devices) {
        QMetaObject::invokeMethod(this, [this, devices]() {
            emit sig_deviceListUpdated(devices);
        }, Qt::QueuedConnection);
    });
    sig_conn_->SetDisconnectCallBack([this]() {
        qWarning() << "[AVPlayer] 信令连接已断开";
        {
            std::lock_guard<std::mutex> lock(hud_mutex_);
            hud_.connected = false;
        }
        QMetaObject::invokeMethod(this, [this]() {
            this->PublishHudUpdate();
        }, Qt::QueuedConnection);
    });

    sig_conn_->Start();
    sig_conn_->SendListDevices();

    teleop_.reset(new TeleopController(sig_conn_));
    teleop_->Start();
    PublishHudUpdate();
    return true;
}

bool AVPlayer::OpenUrl(const QString& url)
{
    const bool isLive = url.startsWith("rtmp://", Qt::CaseInsensitive) ||
                        url.startsWith("rtsp://", Qt::CaseInsensitive) ||
                        url.startsWith("http://", Qt::CaseInsensitive) ||
                        url.startsWith("https://", Qt::CaseInsensitive);
    playback_paused_.store(false);
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        hud_ = TeleopHudSnapshot{};
        hud_.is_playback = !isLive;
        hud_.playback_source = QFileInfo(url).fileName();
        if (hud_.playback_source.isEmpty())
        {
            hud_.playback_source = url;
        }
    }
    playbackHealth_.reset();
    retryUrl_=isLive && !sig_conn_ ? url : QString();
    bool ok = HandleStartStream(url);
    if (!ok && !retryUrl_.isEmpty()) RetryLive();
    PublishHudUpdate();
    return ok;
}

bool AVPlayer::StartRecording(const QString& filePath)
{
    QString path = filePath;
    if (path.isEmpty())
    {
        const QString recDir = QStringLiteral("E:/Downloads/GoogleDownloads");
        QDir().mkpath(recDir);
        path = QString("%1/teleop_rec_%2.flv")
            .arg(recDir, QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"));
    }

    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        pending_record_path_ = path;
        hud_.is_recording = true;
        hud_.record_file = QFileInfo(path).fileName();
    }

    if (avDEMuxer_)
    {
        avDEMuxer_->StartRecording(path.toStdString());
    }
    PublishHudUpdate();
    return true;
}

void AVPlayer::StopRecording()
{
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        pending_record_path_.clear();
        hud_.is_recording = false;
        hud_.record_file.clear();
    }

    if (avDEMuxer_)
    {
        avDEMuxer_->StopRecording();
    }
    PublishHudUpdate();
}

bool AVPlayer::IsRecording() const
{
    if (avDEMuxer_ && avDEMuxer_->IsRecording())
    {
        return true;
    }
    std::lock_guard<std::mutex> lock(hud_mutex_);
    return !pending_record_path_.isEmpty();
}

void AVPlayer::Seek(double targetSec)
{
    if (targetSec < 0.0)
    {
        targetSec = 0.0;
    }
    if (avDEMuxer_)
    {
        avDEMuxer_->Seek(targetSec);
    }
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        hud_.playback_pos_sec = targetSec;
    }
    PublishHudUpdate();
}

void AVPlayer::SeekRelative(double deltaSec)
{
    double cur = 0.0;
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        cur = hud_.playback_pos_sec;
    }
    Seek(cur + deltaSec);
}

void AVPlayer::SetPlaybackSpeed(double speed)
{
    if (speed < 0.25) speed = 0.25;
    if (speed > 4.0) speed = 4.0;
    playback_speed_.store(speed);
    qDebug() << "[Playback] 播放倍速切换 ->" << speed << "x";
    PublishHudUpdate();
}

void AVPlayer::SetPlaybackPaused(bool paused)
{
    playback_paused_.store(paused);
    PublishHudUpdate();
}

void AVPlayer::TogglePlaybackPaused()
{
    playback_paused_.store(!playback_paused_.load());
    PublishHudUpdate();
}

bool AVPlayer::StartRemoteRecording(const QString& tag)
{
    if (!sig_conn_ || sig_conn_->IsClosed())
    {
        qWarning() << "[RemoteRec] 信令未连接，无法触发远端录像";
        return false;
    }
    sig_conn_->SendRecordCtrl(RECORD_START, tag.toStdString());
    return true;
}

bool AVPlayer::StopRemoteRecording()
{
    if (!sig_conn_ || sig_conn_->IsClosed())
    {
        return false;
    }
    sig_conn_->SendRecordCtrl(RECORD_STOP);
    return true;
}

bool AVPlayer::IsRemoteRecording() const
{
    std::lock_guard<std::mutex> lock(hud_mutex_);
    return hud_.remote_recording;
}

void AVPlayer::HandleRecordStatus(const RecordCtrl_body& st)
{
    const QString detail = QString::fromStdString(st.GetDetail());
    qDebug().noquote() << QString("[RemoteRec] 回执 action=%1 result=%2 recording=%3 detail=%4")
        .arg(static_cast<int>(st.action))
        .arg(static_cast<int>(st.result))
        .arg(static_cast<int>(st.recording))
        .arg(detail);
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        hud_.remote_recording = (st.recording != 0);
        hud_.remote_record_detail = detail;
    }
    QMetaObject::invokeMethod(this, [this]() {
        this->PublishHudUpdate();
    }, Qt::QueuedConnection);
}

TeleopHudSnapshot AVPlayer::GetHudSnapshot() const
{
    TeleopHudSnapshot snap;
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        snap = hud_;
    }
    snap.teleop_mode = teleop_mode_.load();
    snap.playback_paused = playback_paused_.load();
    snap.playback_speed = playback_speed_.load();
    snap.live_lag_ms = static_cast<double>(live_lag_ms_x10_.load()) / 10.0;
    snap.live_dropped_frames = live_dropped_frames_.load();
    if (avContext_)
    {
        if (snap.is_playback && avContext_->videoDuration > 0.0)
        {
            snap.playback_dur_sec = avContext_->videoDuration;
        }
        snap.segment_count = avContext_->segment_count.load();
        snap.current_segment = avContext_->current_segment.load();
    }
    if (avDEMuxer_)
    {
        snap.is_recording = avDEMuxer_->IsRecording();
    }
    if (teleop_)
    {
        TeleopController::Stats st = teleop_->GetStats();
        snap.tx_hz = st.tx_hz;
        snap.max_jitter_ms = st.max_jitter_ms;
        snap.paused = st.paused;
        snap.gamepad_connected = st.gamepad_connected;
        snap.gimbal_locked = st.gimbal_locked;
    }
    return snap;
}

void AVPlayer::HandleRobotState(const RobotState_body& st)
{
    const int64_t nowMs = SigConnection::SteadyNowMs();
    int64_t rtt = -1;

    bool shouldLog = false;
    TeleopHudSnapshot snapCopy;
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        // 仅在机器人刚收到新鲜指令（cmd_age_ms <= 1000ms）时计算 RTT：
        // 若指令流暂停（如 TX-PAUSED），cmd_age_ms 会持续增长到几十秒，
        // 此时跨系统单调时钟（如 Windows 与 WSL2）的微小频偏会被放大成几秒假 RTT。
        if (st.cmd_age_ms <= 1000 &&
            st.last_cmd_ts >= static_cast<uint64_t>(connect_steady_ms_) &&
            connect_steady_ms_ > 0 &&
            nowMs >= static_cast<int64_t>(st.last_cmd_ts))
        {
            if (st.last_seq != last_rtt_seq_ || last_valid_rtt_ms_ < 0)
            {
                int64_t raw = nowMs - static_cast<int64_t>(st.last_cmd_ts) - static_cast<int64_t>(st.cmd_age_ms);
                last_rtt_seq_ = st.last_seq;
                last_valid_rtt_ms_ = (raw >= 0) ? raw : 0;
            }
            rtt = last_valid_rtt_ms_;
        }
        else
        {
            last_valid_rtt_ms_ = -1;
        }

        hud_.telemetry_received = true;
        hud_.is_controller = (st.is_controller != 0);
        hud_.estop = (st.estop != ESTOP_RELEASED);
        hud_.estop_reason = st.reason;
        hud_.last_seq = st.last_seq;
        hud_.rtt_ms = rtt;
        hud_.actual_linear = st.linear;
        hud_.actual_angular = st.angular;
        hud_.pan_deg = st.pan;
        hud_.tilt_deg = st.tilt;
        snapCopy = hud_;

        if ((nowMs - last_log_ms_) >= 1000)
        {
            last_log_ms_ = nowMs;
            shouldLog = true;
        }
    }

    if (shouldLog)
    {
        double txHz = 0.0;
        double jitter = 0.0;
        if (teleop_)
        {
            auto s = teleop_->GetStats();
            txHz = s.tx_hz;
            jitter = s.max_jitter_ms;
        }
        qDebug().noquote() << QString("[Telemetry] self=%1 target=%2 ctrl=%3 estop=%4(%5) v=%6 w=%7 pan=%8 tilt=%9 seq=%10 rtt=%11ms tx=%12Hz jitter=%13ms")
            .arg(snapCopy.self_code)
            .arg(snapCopy.target_code)
            .arg(snapCopy.is_controller ? 1 : 0)
            .arg(snapCopy.estop ? 1 : 0)
            .arg(EstopReasonText(snapCopy.estop_reason))
            .arg(snapCopy.actual_linear, 0, 'f', 2)
            .arg(snapCopy.actual_angular, 0, 'f', 2)
            .arg(snapCopy.pan_deg, 0, 'f', 1)
            .arg(snapCopy.tilt_deg, 0, 'f', 1)
            .arg(snapCopy.last_seq)
            .arg(snapCopy.rtt_ms)
            .arg(txHz, 0, 'f', 1)
            .arg(jitter, 0, 'f', 2);
    }

    QMetaObject::invokeMethod(this, [this]() {
        this->PublishHudUpdate();
    }, Qt::QueuedConnection);
}

void AVPlayer::RetryLive()
{
    // Only direct media URLs are retried. Never reconnect a control channel.
    if (retryBusy_ || retryUrl_.isEmpty() || sig_conn_) return;
    retryBusy_=true;
    StopMedia();
    auto now=SigConnection::SteadyNowMs();
    playbackHealth_.cooldown(now);
    qInfo().noquote()<<QString("{\"event\":\"media_retry\",\"delay_ms\":%1}").arg(playbackHealth_.retry-now);
    retryBusy_=false;
}

void AVPlayer::PublishHudUpdate()
{
    const auto clock=SigConnection::SteadyNowMs();
    if(!retryBusy_ && !retryUrl_.isEmpty() && !sig_conn_ && playbackHealth_.due(clock)) {
        if(!HandleStartStream(retryUrl_)) RetryLive();
    }
    const bool drawLost=playbackHealth_.check(SigConnection::SteadyNowMs(),
            avContext_ && avContext_->live_stream_ended.load());
    if(drawLost) {
        qWarning().noquote()<<"{\"event\":\"display_stalled\"}";
        if(!retryUrl_.isEmpty() && !sig_conn_) RetryLive();
    }
    // 客户端侧视频断流安全看门狗：
    // 实时遥操作过程中若 RTMP 拉流收到 UnpublishNotify/EOF 或超过 2 秒无新解码帧，立即下发 ESTOP_VIDEO_LOST
    if (sig_conn_ && !sig_conn_->IsClosed() && teleop_ && avContext_ && avContext_->is_live_stream.load())
    {
        const bool liveEnded = avContext_->live_stream_ended.load();
        const int64_t nowMs = SigConnection::SteadyNowMs();
        const int64_t lastMs = last_video_frame_ms_.load();
        const bool videoStalled = video_ever_received_.load() && lastMs > 0 && ((nowMs - lastMs) > 2000);
        if ((drawLost || liveEnded || videoStalled) && !video_lost_estop_sent_.exchange(true))
        {
            qWarning().noquote() << QString("[Safety] 客户端检测到视频断流 (liveEnded=%1 stallMs=%2) -> 自动触发 ESTOP_VIDEO_LOST (零速+锁云台)")
                .arg(liveEnded ? 1 : 0)
                .arg(videoStalled ? (nowMs - lastMs) : 0);
            {
                std::lock_guard<std::mutex> lock(hud_mutex_);
                hud_.video_lost = true;
            }
            teleop_->TriggerEstop(ESTOP_VIDEO_LOST);
        }
    }

    emit sig_hudUpdated(GetHudSnapshot());
}

void AVPlayer::audioPlay()
{
    //音频播放，从这个音频帧队列来取pcm去播放
    AVFramePtr frame = nullptr;
    while (!stop_ && avDEMuxer_ && avContext_)
    {
        //判断音频播放大小
        if (!AvailableBytes() || avContext_->audio_queue_.empty())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        avContext_->audio_queue_.pop(frame);
        Write(frame);
    }
}

void AVPlayer::videoPlay()
{
    // 视频播放：
    // - 实时流模式：按视频 PTS 跟踪时钟，落后超阈值（>150ms）或帧队列积压时丢弃过期帧并追到最新帧；
    // - 本地录像回放模式：按视频 PTS 节拍倍速渲染，支持暂停/继续与 Seek（清队重置时钟）。
    using Clock = std::chrono::steady_clock;
    AVFramePtr frame = nullptr;

    // 回放状态
    bool hasStreamOrigin = false;
    double streamOriginPtsSec = 0.0;
    bool hasPacingAnchor = false;
    double pacingAnchorPtsSec = 0.0;
    auto pacingWallStart = Clock::now();
    bool wasPaused = false;
    auto pauseBegin = pacingWallStart;
    uint64_t seenSeekGen = avContext_ ? avContext_->seek_generation.load() : 0;
    double seenSpeed = playback_speed_.load();

    // 实时流 PTS 丢过期帧状态
    bool hasLivePtsAnchor = false;
    double liveAnchorPtsMs = 0.0;
    int64_t liveAnchorWallMs = 0;

    while (!stop_ && avDEMuxer_ && avContext_)
    {
        const bool isLive = avContext_->is_live_stream.load();

        if (!isLive && playback_paused_.load())
        {
            if (!wasPaused)
            {
                wasPaused = true;
                pauseBegin = Clock::now();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        else if (wasPaused)
        {
            wasPaused = false;
            pacingWallStart += (Clock::now() - pauseBegin);
        }

        if (avContext_->video_queue_.empty())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        if (isLive)
        {
            const int simLag = sim_render_lag_ms_.load();
            if (simLag > 0)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(simLag));
            }
        }

        avContext_->video_queue_.pop(frame);
        if (!frame)
        {
            continue;
        }

        if (isLive)
        {
            const int64_t nowMs = SigConnection::SteadyNowMs();
            last_video_frame_ms_.store(nowMs);
            video_ever_received_.store(true);


            double lagMs = 0.0;
            const double tb = av_q2d(avContext_->video_src_timebase);
            if (frame->pts != AV_NOPTS_VALUE && tb > 0.0)
            {
                const double framePtsMs = frame->pts * tb * 1000.0;
                if (!hasLivePtsAnchor)
                {
                    hasLivePtsAnchor = true;
                    liveAnchorPtsMs = framePtsMs;
                    liveAnchorWallMs = nowMs;
                }
                else
                {
                    const double expectedPtsMs = liveAnchorPtsMs + static_cast<double>(nowMs - liveAnchorWallMs);
                    const double rawLag = expectedPtsMs - framePtsMs;
                    if (rawLag < -500.0 || rawLag > 10000.0)
                    {
                        liveAnchorPtsMs = framePtsMs;
                        liveAnchorWallMs = nowMs;
                        lagMs = 0.0;
                    }
                    else if (rawLag < 0.0)
                    {
                        liveAnchorPtsMs = framePtsMs;
                        liveAnchorWallMs = nowMs;
                        lagMs = 0.0;
                    }
                    else
                    {
                        lagMs = rawLag;
                    }
                }

                // 若解码队列已空，说明本地没有积压帧；此时小幅正 lag 来自推流端（如 WSL2）与本机的时钟频偏，
                // 逐帧平滑校准锚点（每帧最多吸收 10ms），避免 videoLag 随运行时间持续漂移。
                if (avContext_->video_queue_.empty() && lagMs > 0.0)
                {
                    const double absorb = std::min(lagMs, 10.0);
                    liveAnchorPtsMs -= absorb;
                    lagMs -= absorb;
                }

                constexpr double kStaleDropThresholdMs = 150.0;
                uint64_t droppedBatch = 0;
                if ((lagMs > kStaleDropThresholdMs || avContext_->video_queue_.size() >= 3) &&
                    !avContext_->video_queue_.empty())
                {
                    AVFramePtr newer = nullptr;
                    while (avContext_->video_queue_.pop(newer))
                    {
                        if (newer)
                        {
                            frame = newer;
                            ++droppedBatch;
                        }
                    }
                    if (droppedBatch > 0)
                    {
                        const uint64_t totalDrop = live_dropped_frames_.fetch_add(droppedBatch) + droppedBatch;
                        if (frame->pts != AV_NOPTS_VALUE)
                        {
                            const double newPtsMs = frame->pts * tb * 1000.0;
                            const double expectedPtsMs = liveAnchorPtsMs + static_cast<double>(nowMs - liveAnchorWallMs);
                            lagMs = std::max(0.0, expectedPtsMs - newPtsMs);
                            if (lagMs > kStaleDropThresholdMs)
                            {
                                liveAnchorPtsMs = newPtsMs;
                                liveAnchorWallMs = nowMs;
                                lagMs = 0.0;
                            }
                        }
                        qDebug().noquote() << QString("[VideoSync] 实时播放落后超阈值，丢弃过期帧取最新 batch=%1 totalDrop=%2 lag=%3ms")
                            .arg(droppedBatch)
                            .arg(totalDrop)
                            .arg(lagMs, 0, 'f', 1);
                    }
                }
                live_lag_ms_x10_.store(static_cast<int64_t>(lagMs * 10.0));
            }
        }
        else if (frame->pts != AV_NOPTS_VALUE)
        {
            const uint64_t curSeekGen = avContext_->seek_generation.load();
            const double curSpeed = playback_speed_.load();
            if (curSeekGen != seenSeekGen)
            {
                seenSeekGen = curSeekGen;
                hasPacingAnchor = false;
            }
            if (std::fabs(curSpeed - seenSpeed) > 1e-4)
            {
                seenSpeed = curSpeed;
                hasPacingAnchor = false;
            }

            const double tb = av_q2d(avContext_->video_src_timebase);
            const double ptsSec = (tb > 0.0) ? (frame->pts * tb) : 0.0;
            if (!hasStreamOrigin)
            {
                hasStreamOrigin = true;
                // 若为 .idx 分段回放或起播前已 Seek 到非零位置，时间原点按 0 计，否则以首帧 PTS 为原点
                streamOriginPtsSec = (avContext_->segment_count.load() > 0 || ptsSec >= 0.5) ? 0.0 : ptsSec;
            }

            if (!hasPacingAnchor)
            {
                hasPacingAnchor = true;
                pacingAnchorPtsSec = ptsSec;
                pacingWallStart = Clock::now();
            }
            else
            {
                const double relSec = ptsSec - pacingAnchorPtsSec;
                if (relSec > 0.0 && relSec < 36000.0)
                {
                    const double scaledSec = relSec / (seenSpeed > 0.0 ? seenSpeed : 1.0);
                    auto targetTime = pacingWallStart + std::chrono::milliseconds(static_cast<int64_t>(scaledSec * 1000.0));
                    while (!stop_ && !playback_paused_.load() &&
                           avContext_->seek_generation.load() == seenSeekGen &&
                           std::fabs(playback_speed_.load() - seenSpeed) < 1e-4)
                    {
                        auto now = Clock::now();
                        if (now >= targetTime)
                        {
                            break;
                        }
                        auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(targetTime - now).count();
                        std::this_thread::sleep_for(std::chrono::milliseconds(remainMs > 10 ? 10 : (remainMs > 0 ? remainMs : 1)));
                    }
                    // 若等待期间发生 Seek，直接丢弃旧帧不再渲染
                    if (avContext_->seek_generation.load() != seenSeekGen)
                    {
                        continue;
                    }
                }
            }

            {
                std::lock_guard<std::mutex> lock(hud_mutex_);
                hud_.playback_pos_sec = (ptsSec >= streamOriginPtsSec) ? (ptsSec - streamOriginPtsSec) : 0.0;
            }
        }

        bool notify;
        {
            std::lock_guard<std::mutex> lock(frameMutex_);
            notify=!pendingFrame_;
            if(!notify && isLive) ++live_dropped_frames_;
            pendingFrame_=std::move(frame);
        }
        if(notify) emit sig_repaint();
    }
}

void AVPlayer::resizeEvent(QResizeEvent* event)
{
    OpenGLRender::resizeEvent(event);
}

void AVPlayer::focusOutEvent(QFocusEvent* event)
{
    // 窗口失焦时必须清掉按键状态，防止切窗后机器人保持按住状态继续跑
    if (teleop_)
    {
        teleop_->ClearAllKeys();
    }
    OpenGLRender::focusOutEvent(event);
}

void AVPlayer::wheelEvent(QWheelEvent* event)
{
    if (!teleop_mode_.load() && sig_conn_ && !sig_conn_->IsClosed())
    {
        Wheel_body body;
        // 原代码 body.wheel = event->Wheel; —— QWheelEvent 没有 Wheel 成员，编译不过。
        // 用 angleDelta().y() 判断方向即可。
        body.wheel = static_cast<int8_t>(event->angleDelta().y() >= 0 ? 1 : -1);
        sig_conn_->Send(reinterpret_cast<const char*>(&body), body.len);
    }
    QWidget::wheelEvent(event);
}

void AVPlayer::mouseMoveEvent(QMouseEvent* event)
{
    if (!teleop_mode_.load() && sig_conn_ && !sig_conn_->IsClosed())
    {
        MouseMove_body body;
        this->GetPosRation(body);
        sig_conn_->Send(reinterpret_cast<const char*>(&body), body.len);
    }
    QWidget::mouseMoveEvent(event);
}

void AVPlayer::mousePressEvent(QMouseEvent* event)
{
    setFocus();
    emit sig_clicked();
    if (!teleop_mode_.load() && sig_conn_ && !sig_conn_->IsClosed())
    {
        Mouse_body body;
        body.type = MouseKeyType::PRESS;
        body.mouseButtons = static_cast<MouseType>(event->button());
        sig_conn_->Send(reinterpret_cast<const char*>(&body), body.len);
    }
    QWidget::mousePressEvent(event);
}

void AVPlayer::mouseDoubleClickEvent(QMouseEvent* event)
{
    emit sig_doubleClicked();
    QWidget::mouseDoubleClickEvent(event);
}

void AVPlayer::mouseReleaseEvent(QMouseEvent* event)
{
    if (!teleop_mode_.load() && sig_conn_ && !sig_conn_->IsClosed())
    {
        Mouse_body body;
        body.type = MouseKeyType::RELEASE;
        body.mouseButtons = static_cast<MouseType>(event->button());
        sig_conn_->Send(reinterpret_cast<const char*>(&body), body.len);
    }
    QWidget::mouseReleaseEvent(event);
}

void AVPlayer::keyPressEvent(QKeyEvent* event)
{
    // 本地录像回放模式：Space 暂停/继续，左右方向键快退/快进 5 秒，[ / ] 调节倍速
    if (!sig_conn_ && avContext_ && !avContext_->is_live_stream.load())
    {
        if (event->key() == Qt::Key_Space && !event->isAutoRepeat())
        {
            TogglePlaybackPaused();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Left)
        {
            SeekRelative(-5.0);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Right)
        {
            SeekRelative(5.0);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_BracketLeft || event->key() == Qt::Key_Minus)
        {
            SetPlaybackSpeed(GetPlaybackSpeed() * 0.5);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_BracketRight || event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal)
        {
            SetPlaybackSpeed(GetPlaybackSpeed() * 2.0);
            event->accept();
            return;
        }
    }

    // F8 切换客户端免转码录像（仅无修饰键时响应，避免与外部录屏软件组合键冲突）
    if (event->key() == Qt::Key_F8 && event->modifiers() == Qt::NoModifier && !event->isAutoRepeat())
    {
        if (IsRecording())
        {
            StopRecording();
        }
        else
        {
            StartRecording(QString());
        }
        event->accept();
        return;
    }

    // F10 通过信令 RECORD_CTRL 启停机器人远端录像（仅无修饰键时响应）
    if (event->key() == Qt::Key_F10 && event->modifiers() == Qt::NoModifier && !event->isAutoRepeat() && sig_conn_ && !sig_conn_->IsClosed())
    {
        if (IsRemoteRecording())
        {
            StopRemoteRecording();
        }
        else
        {
            StartRemoteRecording(QStringLiteral("manual"));
        }
        event->accept();
        return;
    }

    if (event->key() == Qt::Key_Tab && !event->isAutoRepeat())
    {
        bool next = !teleop_mode_.load();
        teleop_mode_.store(next);
        if (!next && teleop_)
        {
            teleop_->ClearAllKeys();
        }
        qDebug() << "[AVPlayer] 切换模式 ->" << (next ? "TELEOP" : "DESKTOP");
        PublishHudUpdate();
        event->accept();
        return;
    }

    if (teleop_mode_.load() && teleop_)
    {
        if (event->isAutoRepeat())
        {
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Space)
        {
            teleop_->TriggerEstop();
            PublishHudUpdate();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        {
            // 按 Enter 解除急停时若指令流处于 F9 暂停态，同步恢复发送，防止解除急停后 WASD 仍无响应
            if (teleop_->IsPaused())
            {
                teleop_->SetPaused(false);
            }
            teleop_->ReleaseEstop();
            PublishHudUpdate();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_F9 && event->modifiers() == Qt::NoModifier)
        {
            teleop_->SetPaused(!teleop_->IsPaused());
            PublishHudUpdate();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_L)
        {
            teleop_->SetGimbalLocked(!teleop_->IsGimbalLocked());
            PublishHudUpdate();
            event->accept();
            return;
        }
        if (teleop_->HandleKey(event->key(), true))
        {
            event->accept();
            return;
        }
    }

    if (!teleop_mode_.load() && sig_conn_ && !sig_conn_->IsClosed())
    {
        Key_body body;
        body.type = MouseKeyType::PRESS;
        body.key = static_cast<uint16_t>(event->key());
        sig_conn_->Send(reinterpret_cast<const char*>(&body), body.len);
    }
    QWidget::keyPressEvent(event);
}

void AVPlayer::keyReleaseEvent(QKeyEvent* event)
{
    if (teleop_mode_.load() && teleop_)
    {
        if (event->isAutoRepeat())
        {
            event->accept();
            return;
        }
        if (teleop_->HandleKey(event->key(), false))
        {
            event->accept();
            return;
        }
    }

    if (!teleop_mode_.load() && sig_conn_ && !sig_conn_->IsClosed())
    {
        Key_body body;
        // 原实现把 type 写进了 key 字段然后又被覆盖，松开事件从没被正确标记
        body.type = MouseKeyType::RELEASE;
        body.key = static_cast<uint16_t>(event->key());
        sig_conn_->Send(reinterpret_cast<const char*>(&body), body.len);
    }
    QWidget::keyReleaseEvent(event);
}

void AVPlayer::HandleStopStream()
{
    //停止拉流
    StopMedia();
}

bool AVPlayer::HandleStartStream(const QString& streamAddr)
{
    // 如果之前正在播，先干净回收
    StopMedia();

    // 停止过之后再开：StopMedia() 已经把 avDEMuxer_ 置空，必须重建
    if (!avDEMuxer_)
    {
        avDEMuxer_.reset(new AVDEMuxer(avContext_));
    }

    // 如果在流就绪前已预设录像路径（如 --record），立即挂载到新建的 demuxer
    {
        std::lock_guard<std::mutex> lock(hud_mutex_);
        if (!pending_record_path_.isEmpty())
        {
            avDEMuxer_->StartRecording(pending_record_path_.toStdString());
            hud_.is_recording = true;
            hud_.record_file = QFileInfo(pending_record_path_).fileName();
        }
    }

    // 原实现从不复位 stop_，第二次开始拉流时两个播放线程会立刻退出
    stop_ = false;
    video_ever_received_.store(false);
    video_lost_estop_sent_.store(false);
    last_video_frame_ms_.store(0);
    live_lag_ms_x10_.store(0);
    live_dropped_frames_.store(0);
    if (avContext_)
    {
        avContext_->live_stream_ended.store(false);
    }

    // Open() only starts a worker; do not race its is_live_stream classification.
    const bool live = streamAddr.startsWith("rtmp://",Qt::CaseInsensitive)
                   || streamAddr.startsWith("rtsp://",Qt::CaseInsensitive)
                   || streamAddr.startsWith("http://",Qt::CaseInsensitive)
                   || streamAddr.startsWith("https://",Qt::CaseInsensitive);
    avContext_->is_live_stream.store(live);
    if (!avDEMuxer_->Open(streamAddr.toStdString()))
    {
        qDebug() << "打开流失败: " << streamAddr;
        return false;
    }

    if(live)
        playbackHealth_.begin(SigConnection::SteadyNowMs());
    audioThread_.reset(new std::thread([this]() {
        this->audioPlay();
    }));

    videoThread_.reset(new std::thread([this]() {
        this->videoPlay();
    }));

    return true;
}
