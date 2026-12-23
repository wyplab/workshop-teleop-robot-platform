#ifndef PULLERWGT_H
#define PULLERWGT_H
#include "AVPlayer.h"
#include <QMainWindow>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QComboBox>
#include <QStringList>
#include <QCloseEvent>

class PullerWgt : public QMainWindow
{
    Q_OBJECT
public:
    explicit PullerWgt(EventLoop* loop, QWidget *parent = nullptr);
    bool Connect(QString ip, uint16_t port, QString code, QString selfCode = QString());
    // 直接播放一个流地址或本地录像文件（支持 .flv / .mp4 / .idx 分段索引）
    bool Open(const QString& url);
    bool StartRecording(const QString& filePath);
    void Seek(double targetSec);
    void SetPlaybackSpeed(double speed);
    void SetExcludedDeviceCode(const QString& code) { excludedDeviceCode_ = code; }
    void SetAvailableDevices(const QStringList& devices);
    AVPlayer* Player() { return player_.get(); }

signals:
    void sig_switchToMulti(const QStringList& codes);
    void sig_exitRequested();

protected:
    virtual void resizeEvent(QResizeEvent *event) override;
    virtual void closeEvent(QCloseEvent *event) override;

private slots:
    void OnHudUpdated(const TeleopHudSnapshot& snap);
    void OnDeviceListUpdated(const QStringList& devices);
    void OnSwitchDeviceClicked();

private:
    void UpdateTopBarMode(bool teleopMode);

private:
    std::unique_ptr<AVPlayer> player_;
    QLabel* hudLabel_ = nullptr;

    // 顶部控制栏：切换设备、急停/解除、本地录像、退出控制/回放
    QWidget* topBar_ = nullptr;
    QLabel* devLabel_ = nullptr;
    QComboBox* deviceCombo_ = nullptr;
    QPushButton* refreshDevBtn_ = nullptr;
    QPushButton* switchDevBtn_ = nullptr;
    QPushButton* openFileBtn_ = nullptr;
    QPushButton* estopBtn_ = nullptr;
    QPushButton* recBtn_ = nullptr;
    QPushButton* exitBtn_ = nullptr;

    QString sigIp_;
    uint16_t sigPort_ = 0;
    QString currentCode_;
    QString selfCode_;
    QString excludedDeviceCode_;
    bool lastEstopState_ = false;
    bool exitEmitted_ = false;

    // 本地录像回放底部交互控制栏（实时遥操作模式下自动隐藏）
    QWidget* playbackBar_ = nullptr;
    QPushButton* playPauseBtn_ = nullptr;
    QSlider* seekSlider_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QComboBox* speedCombo_ = nullptr;
    bool sliderDragging_ = false;
    double lastDurationSec_ = 0.0;
};

#endif // PULLERWGT_H
