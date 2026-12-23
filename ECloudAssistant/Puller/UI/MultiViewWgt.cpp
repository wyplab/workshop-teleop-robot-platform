#include "MultiViewWgt.h"
#include "TeleopController.h"
#include "../../../common/teleop_protocol.h"
#include <QVBoxLayout>
#include <QUrl>
#include <QUrlQuery>
#include <QFileInfo>
#include <QMetaMethod>
#include <QDebug>

MultiViewWgt::MultiViewWgt(EventLoop* loop, QWidget* parent)
    : QMainWindow(parent)
    , loop_(loop)
{
    setMinimumSize(720, 440);
    resize(1280, 760);
    setWindowTitle(QStringLiteral("ECloudAssistant - Multi-View Teleop Console"));
    setWindowIcon(QIcon(":/UI/brown/center/favicon-32.ico"));
    setStyleSheet("QMainWindow { background-color: #0D1016; }");

    QWidget* root = new QWidget(this);
    QVBoxLayout* rootLayout = new QVBoxLayout(root);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 顶部控制栏：切换多路设备、一键切换当前主控画面、安全退出分屏
    topBar_ = new QWidget(root);
    topBar_->setFixedHeight(42);
    topBar_->setStyleSheet(
        "QWidget { background-color: #181C24; border-bottom: 1px solid #2A3140; }"
        "QLabel { color: #D7DFEC; font-family: 'Microsoft YaHei UI', sans-serif; font-size: 12px; border: none; }"
        "QLineEdit { background-color: #242C3B; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 4px; padding: 3px 8px; font-size: 12px; }"
        "QPushButton { background-color: #2A3447; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
        "QPushButton:hover { background-color: #35435B; }");

    QHBoxLayout* topLayout = new QHBoxLayout(topBar_);
    topLayout->setContentsMargins(10, 4, 10, 4);
    topLayout->setSpacing(8);

    QLabel* label = new QLabel(QStringLiteral("多路设备:"), topBar_);
    codesEdit_ = new QLineEdit(topBar_);
    codesEdit_->setMinimumWidth(210);
    codesEdit_->setMaximumWidth(280);
    codesEdit_->setPlaceholderText(QStringLiteral("逗号分隔，如 robot01,robot02"));

    switchBtn_ = new QPushButton(QStringLiteral("切换设备"), topBar_);
    switchBtn_->setFocusPolicy(Qt::NoFocus);
    switchBtn_->setStyleSheet(
        "QPushButton { background-color: #1B6B68; color: #FFFFFF; border: 1px solid #26A69A; border-radius: 4px; padding: 4px 10px; font-size: 12px; }"
        "QPushButton:hover { background-color: #238884; }");

    QWidget* focusHost = new QWidget(topBar_);
    focusHost->setStyleSheet("background: transparent; border: none;");
    focusBtnLayout_ = new QHBoxLayout(focusHost);
    focusBtnLayout_->setContentsMargins(4, 0, 4, 0);
    focusBtnLayout_->setSpacing(6);

    exitBtn_ = new QPushButton(QStringLiteral("退出分屏"), topBar_);
    exitBtn_->setFocusPolicy(Qt::NoFocus);
    exitBtn_->setStyleSheet(
        "QPushButton { background-color: #4A2328; color: #FFCDD2; border: 1px solid #A93226; border-radius: 4px; padding: 4px 12px; font-size: 12px; }"
        "QPushButton:hover { background-color: #922B21; color: #FFFFFF; }");

    topLayout->addWidget(label);
    topLayout->addWidget(codesEdit_);
    topLayout->addWidget(switchBtn_);
    topLayout->addWidget(focusHost);
    topLayout->addStretch(1);
    topLayout->addWidget(exitBtn_);

    rootLayout->addWidget(topBar_, 0);

    gridContainer_ = new QWidget(root);
    gridLayout_ = new QGridLayout(gridContainer_);
    gridLayout_->setContentsMargins(6, 6, 6, 6);
    gridLayout_->setSpacing(6);
    rootLayout->addWidget(gridContainer_, 1);

    setCentralWidget(root);

    connect(switchBtn_, &QPushButton::clicked, this, &MultiViewWgt::OnSwitchDevicesClicked);
    connect(codesEdit_, &QLineEdit::returnPressed, this, &MultiViewWgt::OnSwitchDevicesClicked);
    connect(exitBtn_, &QPushButton::clicked, this, [this]() {
        this->close();
    });
}

MultiViewWgt::~MultiViewWgt()
{
    CloseAllTiles();
}

void MultiViewWgt::CloseAllTiles()
{
    for (Tile& t : tiles_)
    {
        if (t.player)
        {
            t.player->Disconnect();
            delete t.player;
            t.player = nullptr;
        }
        if (t.focusBtn)
        {
            focusBtnLayout_->removeWidget(t.focusBtn);
            delete t.focusBtn;
            t.focusBtn = nullptr;
        }
        if (t.frame)
        {
            gridLayout_->removeWidget(t.frame);
            delete t.frame;
            t.frame = nullptr;
        }
    }
    tiles_.clear();
    activeIndex_ = -1;
    maximizedIndex_ = -1;
    for (int r = 0; r < 2; ++r) gridLayout_->setRowStretch(r, 0);
    for (int c = 0; c < 2; ++c) gridLayout_->setColumnStretch(c, 0);
}

bool MultiViewWgt::OpenRobots(const QString& sigIp, uint16_t sigPort,
                              const QStringList& robotCodes, const QString& selfPrefix)
{
    sigIp_ = sigIp;
    sigPort_ = sigPort;
    selfPrefix_ = selfPrefix;

    QStringList cleaned;
    QStringList sources;
    for (int i = 0; i < robotCodes.size() && i < 4; ++i)
    {
        const QString code = robotCodes.at(i).trimmed();
        if (code.isEmpty()) continue;
        cleaned.append(code);
        QString uri = QString("sig://%1:%2/%3").arg(sigIp).arg(sigPort).arg(code);
        if (!selfPrefix.isEmpty())
        {
            uri += QString("?self=%1_%2").arg(selfPrefix).arg(i + 1);
        }
        sources.append(uri);
    }
    if (codesEdit_ && !cleaned.isEmpty())
    {
        codesEdit_->setText(cleaned.join(','));
    }
    return OpenSources(sources);
}

bool MultiViewWgt::OpenSources(const QStringList& sources)
{
    if (sources.isEmpty())
    {
        return false;
    }

    CloseAllTiles();
    exitEmitted_ = false;

    const int count = qMin(sources.size(), 4);
    const int cols = (count <= 1) ? 1 : 2;
    const int rows = (count <= 2) ? 1 : 2;

    setWindowTitle(QString("ECloudAssistant - Multi-View [%1x%2 | %3 路]")
        .arg(rows).arg(cols).arg(count));

    QStringList discoveredCodes;
    bool anyOk = false;
    for (int i = 0; i < count; ++i)
    {
        const QString spec = sources.at(i).trimmed();
        Tile tile;
        tile.gridRow = i / cols;
        tile.gridCol = i % cols;

        tile.frame = new QFrame(gridContainer_);
        tile.frame->setFrameShape(QFrame::Box);
        tile.frame->setStyleSheet("QFrame { background-color: #141820; border: 2px solid #2A3140; border-radius: 4px; }");

        QVBoxLayout* tileLayout = new QVBoxLayout(tile.frame);
        tileLayout->setContentsMargins(2, 2, 2, 2);
        tileLayout->setSpacing(0);

        tile.player = new AVPlayer(loop_, tile.frame);
        tileLayout->addWidget(tile.player, 1);

        tile.badge = new QLabel(tile.player);
        tile.badge->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tile.badge->setFocusPolicy(Qt::NoFocus);
        tile.badge->move(10, 10);

        gridLayout_->addWidget(tile.frame, tile.gridRow, tile.gridCol);

        const int idx = static_cast<int>(tiles_.size());
        bool ok = false;
        QString shortName;
        if (spec.startsWith("sig://", Qt::CaseInsensitive))
        {
            QUrl u(spec);
            const QString host = u.host();
            const uint16_t port = static_cast<uint16_t>(u.port(6539));
            QString code = u.path();
            if (code.startsWith('/')) code.remove(0, 1);
            QUrlQuery q(u);
            const QString selfCode = q.queryItemValue("self");
            if (sigIp_.isEmpty()) sigIp_ = host;
            if (sigPort_ == 0) sigPort_ = port;
            discoveredCodes.append(code);
            shortName = code;
            tile.title = QString("ROBOT:%1").arg(code);
            ok = tile.player->Connect(host, port, code, selfCode);
        }
        else
        {
            tile.title = QFileInfo(spec).fileName();
            if (tile.title.isEmpty()) tile.title = spec;
            shortName = tile.title;
            ok = tile.player->OpenUrl(spec);
        }
        anyOk = anyOk || ok;

        tile.focusBtn = new QPushButton(QString("#%1 %2").arg(idx + 1).arg(shortName), topBar_);
        tile.focusBtn->setFocusPolicy(Qt::NoFocus);
        focusBtnLayout_->addWidget(tile.focusBtn);

        connect(tile.focusBtn, &QPushButton::clicked, this, [this, idx]() {
            SetActiveTile(idx);
        });
        connect(tile.player, &AVPlayer::sig_clicked, this, [this, idx]() {
            SetActiveTile(idx);
        });
        connect(tile.player, &AVPlayer::sig_doubleClicked, this, [this, idx]() {
            ToggleMaximizeTile(idx);
        });
        connect(tile.player, &AVPlayer::sig_hudUpdated, this, [this, idx](const TeleopHudSnapshot& snap) {
            UpdateTileBadge(idx, snap);
        }, Qt::QueuedConnection);

        tiles_.push_back(tile);
        UpdateTileBadge(idx, tile.player->GetHudSnapshot());
    }

    if (codesEdit_ && codesEdit_->text().trimmed().isEmpty() && !discoveredCodes.isEmpty())
    {
        codesEdit_->setText(discoveredCodes.join(','));
    }

    for (int r = 0; r < rows; ++r) gridLayout_->setRowStretch(r, 1);
    for (int c = 0; c < cols; ++c) gridLayout_->setColumnStretch(c, 1);

    if (!tiles_.empty())
    {
        SetActiveTile(0);
    }

    qDebug() << "[MultiView] 启动多画面渲染 count=" << static_cast<int>(tiles_.size())
             << "grid=" << rows << "x" << cols;
    return anyOk;
}

void MultiViewWgt::OnSwitchDevicesClicked()
{
    if (!codesEdit_ || sigIp_.isEmpty() || sigPort_ == 0)
    {
        if (activeIndex_ >= 0 && activeIndex_ < static_cast<int>(tiles_.size()) && tiles_[activeIndex_].player)
        {
            tiles_[activeIndex_].player->setFocus();
        }
        return;
    }

    QStringList parts = codesEdit_->text().split(',', Qt::SkipEmptyParts);
    for (QString& s : parts) s = s.trimmed();
    parts.removeAll(QString());

    if (parts.isEmpty())
    {
        return;
    }

    if (parts.size() == 1 && isSignalConnected(QMetaMethod::fromSignal(&MultiViewWgt::sig_switchToSingle)))
    {
        emit sig_switchToSingle(parts.first());
        return;
    }

    OpenRobots(sigIp_, sigPort_, parts, selfPrefix_);
}

void MultiViewWgt::closeEvent(QCloseEvent* event)
{
    CloseAllTiles();
    if (!exitEmitted_)
    {
        exitEmitted_ = true;
        emit sig_exitRequested();
    }
    QMainWindow::closeEvent(event);
}

void MultiViewWgt::SetActiveTile(int index)
{
    if (index < 0 || index >= static_cast<int>(tiles_.size()))
    {
        return;
    }
    activeIndex_ = index;
    for (int i = 0; i < static_cast<int>(tiles_.size()); ++i)
    {
        AVPlayer* p = tiles_[i].player;
        if (!p) continue;
        if (TeleopController* ctrl = p->GetTeleopController())
        {
            ctrl->SetGamepadEnabled(i == activeIndex_);
            if (i != activeIndex_)
            {
                ctrl->ClearAllKeys();
            }
        }
        if (i == activeIndex_)
        {
            p->setFocus();
        }
        UpdateTileBadge(i, p->GetHudSnapshot());
    }
    UpdateTileBorders();
    qDebug() << "[MultiView] 切换主控窗口 -> Tile" << (activeIndex_ + 1)
             << tiles_[activeIndex_].title;
}

void MultiViewWgt::ToggleMaximizeTile(int index)
{
    if (index < 0 || index >= static_cast<int>(tiles_.size()))
    {
        return;
    }
    if (maximizedIndex_ == index)
    {
        maximizedIndex_ = -1;
        for (Tile& t : tiles_)
        {
            if (t.frame) t.frame->show();
        }
        qDebug() << "[MultiView] 恢复多画面分屏";
    }
    else
    {
        maximizedIndex_ = index;
        for (int i = 0; i < static_cast<int>(tiles_.size()); ++i)
        {
            if (tiles_[i].frame)
            {
                tiles_[i].frame->setVisible(i == index);
            }
        }
        SetActiveTile(index);
        qDebug() << "[MultiView] 全屏放大 Tile" << (index + 1);
    }
}

AVPlayer* MultiViewWgt::PlayerAt(int index)
{
    if (index < 0 || index >= static_cast<int>(tiles_.size()))
    {
        return nullptr;
    }
    return tiles_[index].player;
}

void MultiViewWgt::UpdateTileBorders()
{
    for (int i = 0; i < static_cast<int>(tiles_.size()); ++i)
    {
        const bool isActive = (i == activeIndex_);
        if (tiles_[i].frame)
        {
            tiles_[i].frame->setStyleSheet(QString(
                "QFrame { background-color: #141820; border: %1px solid %2; border-radius: 4px; }")
                .arg(isActive ? 3 : 2)
                .arg(isActive ? "#2ECC71" : "#2A3140"));
        }
        if (tiles_[i].focusBtn)
        {
            tiles_[i].focusBtn->setStyleSheet(isActive
                ? "QPushButton { background-color: #1E8449; color: #FFFFFF; border: 1px solid #2ECC71; border-radius: 4px; padding: 3px 10px; font-size: 12px; font-weight: bold; }"
                : "QPushButton { background-color: #2A3447; color: #CBD5E1; border: 1px solid #3B4963; border-radius: 4px; padding: 3px 10px; font-size: 12px; }");
        }
    }
}

void MultiViewWgt::UpdateTileBadge(int index, const TeleopHudSnapshot& snap)
{
    if (index < 0 || index >= static_cast<int>(tiles_.size()))
    {
        return;
    }
    Tile& t = tiles_[index];
    if (!t.badge) return;

    const bool isActive = (index == activeIndex_);
    QString stateTag;
    QString borderColor = isActive ? "#2ECC71" : "#3B4963";

    if (!snap.target_code.isEmpty())
    {
        if (snap.estop || snap.video_lost)
        {
            stateTag = QStringLiteral("ESTOP");
            borderColor = "#FF3B30";
        }
        else if (!snap.connected)
        {
            stateTag = QStringLiteral("OFFLINE");
            borderColor = "#E74C3C";
        }
        else if (snap.telemetry_received)
        {
            stateTag = snap.is_controller ? QStringLiteral("CTRL") : QStringLiteral("OBS");
        }
        else
        {
            stateTag = QStringLiteral("SYNC");
        }

        QString text = QString("#%1 [%2] %3 | %4 | v=%5 w=%6 pan=%7° lag=%8ms")
            .arg(index + 1)
            .arg(isActive ? QStringLiteral("ACTIVE") : QStringLiteral("STANDBY"))
            .arg(t.title)
            .arg(stateTag)
            .arg(snap.actual_linear, 0, 'f', 2)
            .arg(snap.actual_angular, 0, 'f', 2)
            .arg(snap.pan_deg, 0, 'f', 0)
            .arg(snap.live_lag_ms, 0, 'f', 0);
        t.badge->setText(text);
    }
    else
    {
        QString text = QString("#%1 [%2] %3 | lag=%4ms drop=%5")
            .arg(index + 1)
            .arg(isActive ? QStringLiteral("ACTIVE") : QStringLiteral("VIEW"))
            .arg(t.title)
            .arg(snap.live_lag_ms, 0, 'f', 0)
            .arg(snap.live_dropped_frames);
        t.badge->setText(text);
    }

    t.badge->setStyleSheet(QString(
        "QLabel { background-color: rgba(15, 18, 24, 195); color: #F2F4F8;"
        " border: 1px solid %1; border-radius: 4px; padding: 3px 8px;"
        " font-family: Consolas, 'Microsoft YaHei UI', monospace; font-size: 11px; }")
        .arg(borderColor));
    t.badge->adjustSize();
    t.badge->show();
    t.badge->raise();
}
