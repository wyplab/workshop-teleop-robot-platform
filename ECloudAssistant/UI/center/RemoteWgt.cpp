#include "RemoteWgt.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFileDialog>
#include <QDir>
#include <QMetaObject>
#include <QDebug>
#include "StyleLoader.h"

RemoteWgt::RemoteWgt(QWidget *parent)
    : QWidget{parent}
{
    setWindowFlag(Qt::FramelessWindowHint);
    setAttribute(Qt::WA_StyledBackground);
    setFixedSize(600, 510);

    selfCodeEdit_ = new QLineEdit(this);
    rmoteCodeEdit_ = new QLineEdit(this);
    startRmoteBtn_ = new QPushButton(QStringLiteral("开始远程"), this);
    statusLabel_ = new QLabel(QStringLiteral("等待登录认证获取信令地址..."), this);
    statusLabel_->setAlignment(Qt::AlignCenter);
    statusLabel_->setStyleSheet("QLabel { color: #BDC3C7; font-size: 13px; background: transparent; }");

    onlineHintLabel_ = new QLabel(QStringLiteral("在线设备: 等待刷新（可在左侧「设备列表」查看与切换）"), this);
    onlineHintLabel_->setAlignment(Qt::AlignCenter);
    onlineHintLabel_->setStyleSheet("QLabel { color: #D7E3F0; font-size: 12px; background: transparent; }");

    const QString secondaryBtnStyle =
        "QPushButton { background-color: rgba(24, 28, 36, 200); color: #ECF0F1;"
        " border: 1px solid rgba(255, 255, 255, 70); border-radius: 5px; padding: 6px 12px; font-size: 12px; }"
        "QPushButton:hover { background-color: rgba(45, 58, 78, 230); border-color: #20C4BC; }";
    const QString dangerBtnStyle =
        "QPushButton { background-color: rgba(120, 36, 40, 210); color: #FFEBEE;"
        " border: 1px solid rgba(231, 76, 60, 140); border-radius: 5px; padding: 6px 12px; font-size: 12px; }"
        "QPushButton:hover { background-color: rgba(176, 58, 46, 235); color: #FFFFFF; }";

    playbackBtn_ = new QPushButton(QStringLiteral("录像回放"), this);
    disconnectBtn_ = new QPushButton(QStringLiteral("断开控制"), this);
    logoutBtn_ = new QPushButton(QStringLiteral("退出登录"), this);
    quitBtn_ = new QPushButton(QStringLiteral("退出程序"), this);

    playbackBtn_->setStyleSheet(secondaryBtnStyle);
    disconnectBtn_->setStyleSheet(secondaryBtnStyle);
    logoutBtn_->setStyleSheet(secondaryBtnStyle);
    quitBtn_->setStyleSheet(dangerBtnStyle);

    manager_.reset(new RemoteManager());
    manager_->SetDeviceListCallback([this](const QStringList& devices) {
        QMetaObject::invokeMethod(this, [this, devices]() {
            onlineDevices_ = devices;
            if (devices.isEmpty())
            {
                onlineHintLabel_->setText(QStringLiteral("在线设备: 暂无（请确认 RobotSim 已启动）"));
            }
            else
            {
                onlineHintLabel_->setText(QString("在线设备 (%1): %2")
                    .arg(devices.size()).arg(devices.join(", ")));
                if (rmoteCodeEdit_->text().trimmed().isEmpty())
                {
                    rmoteCodeEdit_->setText(devices.first());
                }
            }
            emit sig_deviceListUpdated(devices);
        }, Qt::QueuedConnection);
    });
    manager_->SetConsoleClosedCallback([this]() {
        QMetaObject::invokeMethod(this, [this]() {
            emit sig_consoleClosed();
        }, Qt::QueuedConnection);
    });

    selfCodeEdit_->setText("345");

    this->setObjectName("RemoteWgt");
    selfCodeEdit_->setObjectName("selfCodeEdit");
    rmoteCodeEdit_->setObjectName("remoteCodeEdit");
    startRmoteBtn_->setObjectName("remoteBtn");

    selfCodeEdit_->setPlaceholderText(QStringLiteral("本机识别码"));
    rmoteCodeEdit_->setPlaceholderText(QStringLiteral("远程设备码（多路用逗号分隔，如 robot01,robot02）"));

    QHBoxLayout* actionRow = new QHBoxLayout();
    actionRow->setSpacing(10);
    actionRow->addStretch(1);
    actionRow->addWidget(playbackBtn_);
    actionRow->addWidget(disconnectBtn_);
    actionRow->addWidget(logoutBtn_);
    actionRow->addWidget(quitBtn_);
    actionRow->addStretch(1);

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addStretch(3);
    layout->addWidget(selfCodeEdit_, 0, Qt::AlignCenter);
    layout->addSpacing(20);
    layout->addWidget(rmoteCodeEdit_, 0, Qt::AlignCenter);
    layout->addSpacing(18);
    layout->addWidget(startRmoteBtn_, 0, Qt::AlignCenter);
    layout->addSpacing(14);
    layout->addLayout(actionRow);
    layout->addSpacing(14);
    layout->addWidget(statusLabel_, 0, Qt::AlignCenter);
    layout->addSpacing(6);
    layout->addWidget(onlineHintLabel_, 0, Qt::AlignCenter);
    layout->addStretch(2);

    StyleLoader::getInstance()->loadStyle(":/UI/brown/main.css", this);

    connect(startRmoteBtn_, &QPushButton::clicked, this, [this]() {
        TriggerStartRemote();
    });
    connect(rmoteCodeEdit_, &QLineEdit::returnPressed, this, [this]() {
        TriggerStartRemote();
    });
    connect(playbackBtn_, &QPushButton::clicked, this, &RemoteWgt::OpenPlaybackDialog);
    connect(disconnectBtn_, &QPushButton::clicked, this, &RemoteWgt::DisconnectRemote);
    connect(logoutBtn_, &QPushButton::clicked, this, &RemoteWgt::Logout);
    connect(quitBtn_, &QPushButton::clicked, this, [this]() {
        emit sig_quitRequested();
    });
}

void RemoteWgt::SetRemoteCode(const QString& code)
{
    rmoteCodeEdit_->setText(code);
}

void RemoteWgt::TriggerStartRemote()
{
    const QString raw = rmoteCodeEdit_->text().trimmed();
    if (raw.isEmpty() || ip_.isEmpty() || port_ == 0)
    {
        qWarning() << "[RemoteWgt] 无法启动远程：code=" << raw << "sig=" << ip_ << port_;
        return;
    }

    QStringList parts = raw.split(',', Qt::SkipEmptyParts);
    for (QString& s : parts) s = s.trimmed();
    parts.removeAll(QString());

    if (parts.size() > 1)
    {
        StartMultiRemote(parts);
    }
    else if (parts.size() == 1)
    {
        StartSingleRemote(parts.first());
    }
}

void RemoteWgt::StartSingleRemote(const QString& code)
{
    const QString c = code.trimmed();
    if (c.isEmpty() || ip_.isEmpty() || port_ == 0)
    {
        return;
    }
    rmoteCodeEdit_->setText(c);
    manager_->StartRemote(ip_, port_, c);
}

void RemoteWgt::StartMultiRemote(const QStringList& codes)
{
    if (codes.isEmpty() || ip_.isEmpty() || port_ == 0)
    {
        return;
    }
    rmoteCodeEdit_->setText(codes.join(','));
    manager_->StartMultiRemote(ip_, port_, codes);
}

void RemoteWgt::DisconnectRemote()
{
    if (manager_)
    {
        manager_->DisconnectActiveConsole();
    }
}

void RemoteWgt::RefreshDeviceList()
{
    if (manager_)
    {
        manager_->RequestDeviceList();
    }
}

void RemoteWgt::OpenPlaybackDialog()
{
    const QString defaultDir = QDir("E:/Downloads/GoogleDownloads").exists()
                                   ? QStringLiteral("E:/Downloads/GoogleDownloads")
                                   : QDir::currentPath();
    const QString file = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("选择录像或索引文件"),
        defaultDir,
        QStringLiteral("录像文件 (*.flv *.mp4 *.idx);;所有文件 (*.*)"));
    if (!file.isEmpty() && manager_)
    {
        manager_->OpenPlayback(file);
    }
}

void RemoteWgt::Logout()
{
    if (manager_)
    {
        manager_->Close();
    }
    ip_.clear();
    port_ = 0;
    onlineDevices_.clear();
    statusLabel_->setText(QStringLiteral("已退出登录，请重新登录认证"));
    statusLabel_->setStyleSheet("QLabel { color: #F39C12; font-size: 13px; background: transparent; }");
    onlineHintLabel_->setText(QStringLiteral("在线设备: 登录后自动获取"));
    emit sig_deviceListUpdated(QStringList());
    emit sig_logoutRequested();
}

void RemoteWgt::Shutdown()
{
    if (manager_)
    {
        manager_->Close();
    }
}

void RemoteWgt::handleLogined(const std::string ip, uint16_t port)
{
    const QString code = selfCodeEdit_->text().trimmed();
    if (code.isEmpty())
    {
        return;
    }
    ip_ = QString::fromStdString(ip);
    port_ = port;
    statusLabel_->setText(QString("信令已就绪: %1:%2  (本机码: %3)").arg(ip_).arg(port_).arg(code));
    statusLabel_->setStyleSheet("QLabel { color: #2ECC71; font-size: 13px; background: transparent; }");
    manager_->Init(ip_, port_, code);
}
