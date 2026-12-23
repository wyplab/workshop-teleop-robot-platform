#include "PullerWgt.h"
#include "TeleopController.h"
#include "../../../common/teleop_protocol.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QFileDialog>
#include <QDir>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <cmath>

namespace
{
    QString ReasonLabel(uint8_t reason)
    {
        switch (reason)
        {
        case ESTOP_OPERATOR:   return QStringLiteral("OPERATOR");
        case ESTOP_CTRL_LOST:  return QStringLiteral("CTRL_LOST");
        case ESTOP_TIMEOUT:    return QStringLiteral("TIMEOUT");
        case ESTOP_VIDEO_LOST: return QStringLiteral("VIDEO_LOST");
        default:               return QStringLiteral("NONE");
        }
    }

    QString FormatSec(double sec)
    {
        if (sec < 0.0) sec = 0.0;
        int total = static_cast<int>(sec);
        int m = total / 60;
        int s = total % 60;
        return QString("%1:%2").arg(m, 2, 10, QChar('0')).arg(s, 2, 10, QChar('0'));
    }
}

PullerWgt::PullerWgt(EventLoop* loop, QWidget *parent)
    : QMainWindow{parent}
{
    this->setMinimumSize(640, 380);
    this->resize(920, 580);
    setWindowTitle(QString("ECloudAssistant - Teleop Console"));
    setWindowIcon(QIcon(":/UI/brown/center/favicon-32.ico"));
    setStyleSheet("background-color:#121212;");

    QWidget* container = new QWidget(this);
    QVBoxLayout* rootLayout = new QVBoxLayout(container);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 顶部操作栏：设备切换、急停/解除、本地录像、退出控制/回放
    topBar_ = new QWidget(container);
    topBar_->setFixedHeight(42);
    topBar_->setStyleSheet(
        "QWidget { background-color: #181C24; border-bottom: 1px solid #2A3140; }"
        "QLabel { color: #D7DFEC; font-family: 'Microsoft YaHei UI', sans-serif; font-size: 12px; border: none; }"
        "QComboBox { background-color: #242C3B; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 4px; padding: 3px 8px; font-size: 12px; }"
        "QComboBox QAbstractItemView { background-color: #1F2633; color: #F2F4F8; selection-background-color: #2D6CDF; }"
        "QPushButton { background-color: #2A3447; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
        "QPushButton:hover { background-color: #35435B; }");

    QHBoxLayout* topLayout = new QHBoxLayout(topBar_);
    topLayout->setContentsMargins(10, 4, 10, 4);
    topLayout->setSpacing(8);

    devLabel_ = new QLabel(QStringLiteral("设备:"), topBar_);

    deviceCombo_ = new QComboBox(topBar_);
    deviceCombo_->setEditable(true);
    deviceCombo_->setMinimumWidth(185);
    deviceCombo_->setInsertPolicy(QComboBox::NoInsert);
    if (deviceCombo_->lineEdit())
    {
        deviceCombo_->lineEdit()->setPlaceholderText(QStringLiteral("robot01 或 robot01,robot02"));
    }

    refreshDevBtn_ = new QPushButton(QStringLiteral("刷新"), topBar_);
    refreshDevBtn_->setFocusPolicy(Qt::NoFocus);

    switchDevBtn_ = new QPushButton(QStringLiteral("切换设备"), topBar_);
    switchDevBtn_->setFocusPolicy(Qt::NoFocus);
    switchDevBtn_->setStyleSheet(
        "QPushButton { background-color: #1B6B68; color: #FFFFFF; border: 1px solid #26A69A; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
        "QPushButton:hover { background-color: #238884; }");

    openFileBtn_ = new QPushButton(QStringLiteral("打开录像..."), topBar_);
    openFileBtn_->setFocusPolicy(Qt::NoFocus);
    openFileBtn_->hide();

    estopBtn_ = new QPushButton(QStringLiteral("急停"), topBar_);
    estopBtn_->setFocusPolicy(Qt::NoFocus);
    estopBtn_->setStyleSheet(
        "QPushButton { background-color: #8E2A2A; color: #FFFFFF; border: 1px solid #C0392B; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
        "QPushButton:hover { background-color: #B03A2E; }");

    recBtn_ = new QPushButton(QStringLiteral("本地录像"), topBar_);
    recBtn_->setFocusPolicy(Qt::NoFocus);

    exitBtn_ = new QPushButton(QStringLiteral("退出控制"), topBar_);
    exitBtn_->setFocusPolicy(Qt::NoFocus);
    exitBtn_->setStyleSheet(
        "QPushButton { background-color: #4A2328; color: #FFCDD2; border: 1px solid #A93226; border-radius: 4px; padding: 4px 12px; font-size: 12px; }"
        "QPushButton:hover { background-color: #922B21; color: #FFFFFF; }");

    topLayout->addWidget(devLabel_);
    topLayout->addWidget(deviceCombo_);
    topLayout->addWidget(refreshDevBtn_);
    topLayout->addWidget(switchDevBtn_);
    topLayout->addWidget(openFileBtn_);
    topLayout->addStretch(1);
    topLayout->addWidget(estopBtn_);
    topLayout->addWidget(recBtn_);
    topLayout->addWidget(exitBtn_);

    rootLayout->addWidget(topBar_, 0);

    player_.reset(new AVPlayer(loop, container));
    rootLayout->addWidget(player_.get(), 1);

    // 底部交互回放条（暂停/继续、进度拖拽 Seek、倍速选择）
    playbackBar_ = new QWidget(container);
    playbackBar_->setFixedHeight(42);
    playbackBar_->setStyleSheet(
        "QWidget { background-color: #181C24; border-top: 1px solid #2A3140; }"
        "QPushButton { background-color: #2A3447; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
        "QPushButton:hover { background-color: #35435B; }"
        "QLabel { color: #D7DFEC; font-family: Consolas, monospace; font-size: 12px; border: none; }"
        "QComboBox { background-color: #242C3B; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 4px; padding: 2px 6px; font-size: 12px; }"
        "QSlider::groove:horizontal { height: 6px; background: #2D3648; border-radius: 3px; }"
        "QSlider::sub-page:horizontal { background: #3498DB; border-radius: 3px; }"
        "QSlider::handle:horizontal { width: 14px; margin: -4px 0; background: #ECF0F1; border: 1px solid #3498DB; border-radius: 7px; }");

    QHBoxLayout* barLayout = new QHBoxLayout(playbackBar_);
    barLayout->setContentsMargins(10, 4, 10, 4);
    barLayout->setSpacing(8);

    playPauseBtn_ = new QPushButton(QStringLiteral("暂停"), playbackBar_);
    playPauseBtn_->setFixedWidth(60);
    playPauseBtn_->setFocusPolicy(Qt::NoFocus);

    QPushButton* backBtn = new QPushButton(QStringLiteral("-5s"), playbackBar_);
    backBtn->setFixedWidth(42);
    backBtn->setFocusPolicy(Qt::NoFocus);

    QPushButton* fwdBtn = new QPushButton(QStringLiteral("+5s"), playbackBar_);
    fwdBtn->setFixedWidth(42);
    fwdBtn->setFocusPolicy(Qt::NoFocus);

    seekSlider_ = new QSlider(Qt::Horizontal, playbackBar_);
    seekSlider_->setRange(0, 1000);
    seekSlider_->setValue(0);
    seekSlider_->setFocusPolicy(Qt::NoFocus);

    timeLabel_ = new QLabel(QStringLiteral("00:00 / 00:00"), playbackBar_);
    timeLabel_->setMinimumWidth(96);

    speedCombo_ = new QComboBox(playbackBar_);
    speedCombo_->setFocusPolicy(Qt::NoFocus);
    speedCombo_->addItem(QStringLiteral("0.5x"), 0.5);
    speedCombo_->addItem(QStringLiteral("1.0x"), 1.0);
    speedCombo_->addItem(QStringLiteral("1.5x"), 1.5);
    speedCombo_->addItem(QStringLiteral("2.0x"), 2.0);
    speedCombo_->addItem(QStringLiteral("4.0x"), 4.0);
    speedCombo_->setCurrentIndex(1);

    barLayout->addWidget(playPauseBtn_);
    barLayout->addWidget(backBtn);
    barLayout->addWidget(fwdBtn);
    barLayout->addWidget(seekSlider_, 1);
    barLayout->addWidget(timeLabel_);
    barLayout->addWidget(speedCombo_);

    playbackBar_->hide();
    rootLayout->addWidget(playbackBar_, 0);
    setCentralWidget(container);

    // 顶部控制栏交互
    connect(refreshDevBtn_, &QPushButton::clicked, this, [this]() {
        if (player_) player_->RequestDeviceList();
        if (player_) player_->setFocus();
    });
    connect(switchDevBtn_, &QPushButton::clicked, this, &PullerWgt::OnSwitchDeviceClicked);
    if (deviceCombo_->lineEdit())
    {
        connect(deviceCombo_->lineEdit(), &QLineEdit::returnPressed, this, &PullerWgt::OnSwitchDeviceClicked);
    }
    connect(deviceCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        OnSwitchDeviceClicked();
    });
    connect(openFileBtn_, &QPushButton::clicked, this, [this]() {
        const QString defaultDir = QDir("E:/Downloads/GoogleDownloads").exists()
                                       ? QStringLiteral("E:/Downloads/GoogleDownloads")
                                       : QDir::currentPath();
        const QString file = QFileDialog::getOpenFileName(
            this,
            QStringLiteral("选择录像或索引文件"),
            defaultDir,
            QStringLiteral("录像文件 (*.flv *.mp4 *.idx);;所有文件 (*.*)"));
        if (!file.isEmpty())
        {
            Open(file);
        }
        if (player_) player_->setFocus();
    });
    connect(estopBtn_, &QPushButton::clicked, this, [this]() {
        if (!player_) return;
        TeleopController* ctrl = player_->GetTeleopController();
        if (!ctrl) return;
        if (lastEstopState_)
        {
            if (ctrl->IsPaused()) ctrl->SetPaused(false);
            ctrl->ReleaseEstop();
        }
        else
        {
            ctrl->TriggerEstop(ESTOP_OPERATOR);
        }
        player_->setFocus();
    });
    connect(recBtn_, &QPushButton::clicked, this, [this]() {
        if (!player_) return;
        if (player_->IsRecording())
        {
            player_->StopRecording();
        }
        else
        {
            player_->StartRecording(QString());
        }
        player_->setFocus();
    });
    connect(exitBtn_, &QPushButton::clicked, this, [this]() {
        this->close();
    });

    // 底部回放栏交互
    connect(playPauseBtn_, &QPushButton::clicked, this, [this]() {
        if (player_) player_->TogglePlaybackPaused();
    });
    connect(backBtn, &QPushButton::clicked, this, [this]() {
        if (player_) player_->SeekRelative(-5.0);
    });
    connect(fwdBtn, &QPushButton::clicked, this, [this]() {
        if (player_) player_->SeekRelative(5.0);
    });
    connect(seekSlider_, &QSlider::sliderPressed, this, [this]() {
        sliderDragging_ = true;
    });
    connect(seekSlider_, &QSlider::sliderReleased, this, [this]() {
        sliderDragging_ = false;
        if (player_ && lastDurationSec_ > 0.0)
        {
            const double ratio = static_cast<double>(seekSlider_->value()) / 1000.0;
            player_->Seek(ratio * lastDurationSec_);
        }
    });
    connect(speedCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (player_ && idx >= 0)
        {
            const double spd = speedCombo_->itemData(idx).toDouble();
            if (spd > 0.0)
            {
                player_->SetPlaybackSpeed(spd);
            }
        }
    });

    // 遥测 HUD 浮层：挂在 AVPlayer（QOpenGLWidget）之上，鼠标穿透，不抢键盘焦点
    hudLabel_ = new QLabel(player_.get());
    hudLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    hudLabel_->setFocusPolicy(Qt::NoFocus);
    hudLabel_->move(12, 12);
    hudLabel_->hide();

    connect(player_.get(), &AVPlayer::sig_hudUpdated,
            this, &PullerWgt::OnHudUpdated, Qt::QueuedConnection);
    connect(player_.get(), &AVPlayer::sig_deviceListUpdated,
            this, &PullerWgt::OnDeviceListUpdated, Qt::QueuedConnection);
}

void PullerWgt::UpdateTopBarMode(bool teleopMode)
{
    if (devLabel_) devLabel_->setVisible(teleopMode);
    if (deviceCombo_) deviceCombo_->setVisible(teleopMode);
    if (refreshDevBtn_) refreshDevBtn_->setVisible(teleopMode);
    if (switchDevBtn_) switchDevBtn_->setVisible(teleopMode);
    if (estopBtn_) estopBtn_->setVisible(teleopMode);
    if (recBtn_) recBtn_->setVisible(teleopMode);
    if (openFileBtn_) openFileBtn_->setVisible(!teleopMode);
    if (exitBtn_)
    {
        exitBtn_->setText(teleopMode ? QStringLiteral("退出控制") : QStringLiteral("退出回放"));
    }
}

bool PullerWgt::Connect(QString ip, uint16_t port, QString code, QString selfCode)
{
    exitEmitted_ = false;
    sigIp_ = ip;
    sigPort_ = port;
    currentCode_ = code.trimmed();
    selfCode_ = selfCode;

    UpdateTopBarMode(true);
    setWindowTitle(QString("ECloudAssistant - Teleop [%1]").arg(currentCode_));
    if (playbackBar_) playbackBar_->hide();

    if (deviceCombo_)
    {
        QSignalBlocker blocker(deviceCombo_);
        if (deviceCombo_->findText(currentCode_) < 0 && !currentCode_.isEmpty())
        {
            deviceCombo_->addItem(currentCode_);
        }
        deviceCombo_->setCurrentText(currentCode_);
    }

    bool ok = player_->Connect(ip, port, currentCode_, selfCode);
    if (player_) player_->setFocus();
    return ok;
}

bool PullerWgt::Open(const QString& url)
{
    exitEmitted_ = false;
    UpdateTopBarMode(false);
    setWindowTitle(QString("ECloudAssistant - Playback [%1]").arg(url));
    bool ok = player_->OpenUrl(url);
    if (player_) player_->setFocus();
    return ok;
}

bool PullerWgt::StartRecording(const QString& filePath)
{
    return player_->StartRecording(filePath);
}

void PullerWgt::Seek(double targetSec)
{
    if (player_)
    {
        player_->Seek(targetSec);
    }
}

void PullerWgt::SetPlaybackSpeed(double speed)
{
    if (player_)
    {
        player_->SetPlaybackSpeed(speed);
    }
}

void PullerWgt::SetAvailableDevices(const QStringList& devices)
{
    OnDeviceListUpdated(devices);
}

void PullerWgt::OnDeviceListUpdated(const QStringList& devices)
{
    if (!deviceCombo_)
    {
        return;
    }
    const QString prevText = deviceCombo_->currentText().trimmed();
    QSignalBlocker blocker(deviceCombo_);
    deviceCombo_->clear();
    for (const QString& dev : devices)
    {
        const QString d = dev.trimmed();
        if (d.isEmpty() || d == excludedDeviceCode_)
        {
            continue;
        }
        if (deviceCombo_->findText(d) < 0)
        {
            deviceCombo_->addItem(d);
        }
    }
    if (!currentCode_.isEmpty() && deviceCombo_->findText(currentCode_) < 0)
    {
        deviceCombo_->insertItem(0, currentCode_);
    }
    deviceCombo_->setCurrentText(prevText.isEmpty() ? currentCode_ : prevText);
}

void PullerWgt::OnSwitchDeviceClicked()
{
    if (!deviceCombo_ || sigIp_.isEmpty() || sigPort_ == 0)
    {
        if (player_) player_->setFocus();
        return;
    }
    const QString raw = deviceCombo_->currentText().trimmed();
    if (raw.isEmpty())
    {
        if (player_) player_->setFocus();
        return;
    }

    QStringList parts = raw.split(',', Qt::SkipEmptyParts);
    for (QString& s : parts) s = s.trimmed();
    parts.removeAll(QString());

    if (parts.size() > 1)
    {
        emit sig_switchToMulti(parts);
        return;
    }

    const QString target = parts.first();
    if (target == currentCode_ && player_ && player_->GetHudSnapshot().connected)
    {
        if (player_) player_->setFocus();
        return;
    }

    Connect(sigIp_, sigPort_, target, selfCode_);
}

void PullerWgt::closeEvent(QCloseEvent *event)
{
    if (player_)
    {
        player_->Disconnect();
    }
    if (!exitEmitted_)
    {
        exitEmitted_ = true;
        emit sig_exitRequested();
    }
    QMainWindow::closeEvent(event);
}

void PullerWgt::OnHudUpdated(const TeleopHudSnapshot& snap)
{
    if (!hudLabel_)
    {
        return;
    }

    // 同步顶部急停与本地录像按钮状态
    lastEstopState_ = snap.estop;
    if (estopBtn_ && estopBtn_->isVisible())
    {
        if (snap.estop)
        {
            estopBtn_->setText(QStringLiteral("解除急停"));
            estopBtn_->setStyleSheet(
                "QPushButton { background-color: #1E8449; color: #FFFFFF; border: 1px solid #2ECC71; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
                "QPushButton:hover { background-color: #27AE60; }");
        }
        else
        {
            estopBtn_->setText(QStringLiteral("急停"));
            estopBtn_->setStyleSheet(
                "QPushButton { background-color: #8E2A2A; color: #FFFFFF; border: 1px solid #C0392B; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
                "QPushButton:hover { background-color: #B03A2E; }");
        }
    }
    if (recBtn_ && recBtn_->isVisible())
    {
        if (snap.is_recording)
        {
            recBtn_->setText(QStringLiteral("● 停止录像"));
            recBtn_->setStyleSheet(
                "QPushButton { background-color: #922B21; color: #FFFFFF; border: 1px solid #E74C3C; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
                "QPushButton:hover { background-color: #B03A2E; }");
        }
        else
        {
            recBtn_->setText(QStringLiteral("本地录像"));
            recBtn_->setStyleSheet(
                "QPushButton { background-color: #2A3447; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
                "QPushButton:hover { background-color: #35435B; }");
        }
    }

    // 本地录像回放 HUD + 底部交互条
    if (snap.is_playback)
    {
        if (playbackBar_ && !playbackBar_->isVisible())
        {
            playbackBar_->show();
        }
        lastDurationSec_ = snap.playback_dur_sec;
        if (playPauseBtn_)
        {
            playPauseBtn_->setText(snap.playback_paused ? QStringLiteral("继续") : QStringLiteral("暂停"));
        }
        if (timeLabel_)
        {
            QString durStr = (snap.playback_dur_sec > 0.0) ? FormatSec(snap.playback_dur_sec) : QStringLiteral("--:--");
            timeLabel_->setText(QString("%1 / %2").arg(FormatSec(snap.playback_pos_sec), durStr));
        }
        if (seekSlider_ && !sliderDragging_ && snap.playback_dur_sec > 0.0)
        {
            int val = static_cast<int>((snap.playback_pos_sec / snap.playback_dur_sec) * 1000.0);
            if (val < 0) val = 0;
            if (val > 1000) val = 1000;
            QSignalBlocker blocker(seekSlider_);
            seekSlider_->setValue(val);
        }
        if (speedCombo_)
        {
            for (int i = 0; i < speedCombo_->count(); ++i)
            {
                if (std::fabs(speedCombo_->itemData(i).toDouble() - snap.playback_speed) < 0.05)
                {
                    if (speedCombo_->currentIndex() != i)
                    {
                        QSignalBlocker blocker(speedCombo_);
                        speedCombo_->setCurrentIndex(i);
                    }
                    break;
                }
            }
        }

        QString stateTag = snap.playback_paused ? QStringLiteral("[已暂停]") : QStringLiteral("[录像回放]");
        QString borderColor = snap.playback_paused ? "#F39C12" : "#3498DB";
        QString durStr = (snap.playback_dur_sec > 0.0) ? FormatSec(snap.playback_dur_sec) : QStringLiteral("--:--");
        QString segStr;
        if (snap.segment_count > 0)
        {
            segStr = QString("  |  SEG %1/%2").arg(snap.current_segment + 1).arg(snap.segment_count);
        }
        QString text = QString("%1  %2 / %3  (%4x)%5  |  %6\nSpace:暂停  ←/→:快退快进5s  [/]:倍速  F8:另存录像")
            .arg(stateTag)
            .arg(FormatSec(snap.playback_pos_sec))
            .arg(durStr)
            .arg(snap.playback_speed, 0, 'f', 1)
            .arg(segStr)
            .arg(snap.playback_source);

        hudLabel_->setStyleSheet(QString(
            "QLabel {"
            "  background-color: rgba(15, 18, 24, 195);"
            "  color: #F2F4F8;"
            "  border: 2px solid %1;"
            "  border-radius: 6px;"
            "  padding: 6px 10px;"
            "  font-family: Consolas, 'Microsoft YaHei UI', monospace;"
            "  font-size: 12px;"
            "}").arg(borderColor));
        hudLabel_->setText(text);
        hudLabel_->adjustSize();
        hudLabel_->show();
        hudLabel_->raise();
        return;
    }

    if (playbackBar_ && playbackBar_->isVisible())
    {
        playbackBar_->hide();
    }

    if (snap.target_code.isEmpty())
    {
        // 直连 RTMP 实时拉流（无信令）也显示简明延迟/丢帧状态
        if (snap.live_dropped_frames > 0 || snap.live_lag_ms > 0.0 || snap.is_recording)
        {
            QString text = QString("[LIVE] %1  lag=%2ms  drop=%3%4")
                .arg(snap.playback_source)
                .arg(snap.live_lag_ms, 0, 'f', 0)
                .arg(snap.live_dropped_frames)
                .arg(snap.is_recording ? QStringLiteral("  | ● REC") : QString());
            hudLabel_->setStyleSheet(
                "QLabel { background-color: rgba(15,18,24,185); color: #F2F4F8; border: 1px solid #3498DB;"
                " border-radius: 5px; padding: 4px 8px; font-family: Consolas, monospace; font-size: 12px; }");
            hudLabel_->setText(text);
            hudLabel_->adjustSize();
            hudLabel_->show();
            hudLabel_->raise();
            return;
        }
        hudLabel_->hide();
        return;
    }

    QString roleTag;
    QString borderColor = "#2ECC71";
    if (!snap.connected)
    {
        roleTag = QStringLiteral("[已断开]");
        borderColor = "#E74C3C";
    }
    else if (snap.estop || snap.video_lost)
    {
        const uint8_t reason = snap.estop ? snap.estop_reason : static_cast<uint8_t>(ESTOP_VIDEO_LOST);
        roleTag = QString("[急停锁存: %1]").arg(ReasonLabel(reason));
        borderColor = "#FF3B30";
    }
    else if (snap.telemetry_received && !snap.is_controller)
    {
        roleTag = QStringLiteral("[观察模式]");
        borderColor = "#F39C12";
    }
    else if (snap.telemetry_received)
    {
        roleTag = QStringLiteral("[控制权]");
        borderColor = "#2ECC71";
    }
    else
    {
        roleTag = QStringLiteral("[等待遥测]");
        borderColor = "#3498DB";
    }

    QString modeTag = snap.teleop_mode ? QStringLiteral("TELEOP") : QStringLiteral("DESKTOP");
    if (snap.gamepad_connected)
    {
        modeTag += QStringLiteral(" | PAD");
    }
    if (snap.gimbal_locked)
    {
        modeTag += QStringLiteral(" | GIMBAL-LOCK");
    }
    if (snap.paused)
    {
        modeTag += QStringLiteral(" | TX-PAUSED");
        if (!snap.estop && !snap.video_lost)
        {
            roleTag = QStringLiteral("[指令已暂停: 按F9或Enter恢复]");
            borderColor = "#F39C12";
        }
    }
    if (snap.is_recording)
    {
        modeTag += QStringLiteral(" | ● LOC-REC");
    }
    if (snap.remote_recording)
    {
        modeTag += QStringLiteral(" | ● REM-REC");
    }

    QString rttStr = (snap.rtt_ms >= 0) ? QString("%1 ms").arg(snap.rtt_ms) : QStringLiteral("--");

    QString text = QString(
        "%1  %2  (%3 -> %4)\n"
        "VEL: v=%5 m/s   w=%6 rad/s   |   GIMBAL: pan=%7°  tilt=%8°\n"
        "LINK: tx=%9 Hz (jitter %10 ms)   RTT=%11   seq=%12   videoLag=%13ms drop=%14\n"
        "WASD:移动  方向键:云台  L:锁云台  Space:急停  Enter:解除  F8:本地录  F9:停发  F10:远端录  Tab:模式")
        .arg(roleTag)
        .arg(modeTag)
        .arg(snap.self_code)
        .arg(snap.target_code)
        .arg(snap.actual_linear, 0, 'f', 2)
        .arg(snap.actual_angular, 0, 'f', 2)
        .arg(snap.pan_deg, 0, 'f', 1)
        .arg(snap.tilt_deg, 0, 'f', 1)
        .arg(snap.tx_hz, 0, 'f', 1)
        .arg(snap.max_jitter_ms, 0, 'f', 2)
        .arg(rttStr)
        .arg(snap.last_seq)
        .arg(snap.live_lag_ms, 0, 'f', 0)
        .arg(snap.live_dropped_frames);

    hudLabel_->setStyleSheet(QString(
        "QLabel {"
        "  background-color: rgba(15, 18, 24, 195);"
        "  color: #F2F4F8;"
        "  border: 2px solid %1;"
        "  border-radius: 6px;"
        "  padding: 6px 10px;"
        "  font-family: Consolas, 'Microsoft YaHei UI', monospace;"
        "  font-size: 12px;"
        "}").arg(borderColor));

    hudLabel_->setText(text);
    hudLabel_->adjustSize();
    hudLabel_->show();
    hudLabel_->raise();
}

void PullerWgt::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    if (hudLabel_ && hudLabel_->isVisible())
    {
        hudLabel_->raise();
    }
}
