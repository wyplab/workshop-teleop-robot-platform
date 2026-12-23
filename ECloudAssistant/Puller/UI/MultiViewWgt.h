#ifndef MULTIVIEWWGT_H
#define MULTIVIEWWGT_H

#include <QMainWindow>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStringList>
#include <QCloseEvent>
#include <memory>
#include <vector>
#include "AVPlayer.h"

class EventLoop;

// 多画面并发监控与遥操作窗口（支持 1×2 / 2×2 网格，最多 4 路独立 OpenGL 视频渲染）：
// - 单击任意子画面或顶部焦点按钮切换主控焦点（绿色高亮边框，独占键盘与手柄输入，其余画面保持视频渲染与遥测）
// - 双击任意子画面放大全屏显示，再次双击恢复分屏布局
// - 顶部栏支持随时切换/重连多路设备，以及一键安全退出分屏并断开全部连接
class MultiViewWgt : public QMainWindow
{
    Q_OBJECT
public:
    explicit MultiViewWgt(EventLoop* loop, QWidget* parent = nullptr);
    ~MultiViewWgt();

    // 按源列表打开多画面：
    // - "sig://ip:port/robotCode" 或 "sig://ip:port/robotCode?self=op1" -> 遥操作信令接入
    // - "rtmp://..." 或本地文件路径 -> 直连拉流 / 回放
    bool OpenSources(const QStringList& sources);

    // 通过同一信令服务器批量打开多个机器人识别码
    bool OpenRobots(const QString& sigIp, uint16_t sigPort,
                    const QStringList& robotCodes, const QString& selfPrefix = QString());

    void CloseAllTiles();
    void SetActiveTile(int index);
    void ToggleMaximizeTile(int index);

    int TileCount() const { return static_cast<int>(tiles_.size()); }
    int ActiveTileIndex() const { return activeIndex_; }
    AVPlayer* PlayerAt(int index);

signals:
    void sig_switchToSingle(const QString& code);
    void sig_exitRequested();

protected:
    virtual void closeEvent(QCloseEvent* event) override;

private slots:
    void OnSwitchDevicesClicked();

private:
    struct Tile
    {
        QFrame* frame = nullptr;
        AVPlayer* player = nullptr;
        QLabel* badge = nullptr;
        QPushButton* focusBtn = nullptr;
        QString title;
        int gridRow = 0;
        int gridCol = 0;
    };

    void UpdateTileBorders();
    void UpdateTileBadge(int index, const TeleopHudSnapshot& snap);

    EventLoop* loop_ = nullptr;
    QWidget* topBar_ = nullptr;
    QLineEdit* codesEdit_ = nullptr;
    QPushButton* switchBtn_ = nullptr;
    QHBoxLayout* focusBtnLayout_ = nullptr;
    QPushButton* exitBtn_ = nullptr;

    QWidget* gridContainer_ = nullptr;
    QGridLayout* gridLayout_ = nullptr;
    std::vector<Tile> tiles_;
    int activeIndex_ = -1;
    int maximizedIndex_ = -1;

    QString sigIp_;
    uint16_t sigPort_ = 0;
    QString selfPrefix_;
    bool exitEmitted_ = false;
};

#endif // MULTIVIEWWGT_H
