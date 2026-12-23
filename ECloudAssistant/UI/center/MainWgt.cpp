#include "MainWgt.h"
#include "RemoteWgt.h"
#include "LoginWgt.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>

MainWgt::MainWgt(QWidget *parent)
    : QWidget{parent}
{
    setWindowFlag(Qt::FramelessWindowHint);
    setAttribute(Qt::WA_StyledBackground);
    setFixedSize(600, 510);

    stackWgt_ = new QStackedWidget(this);
    stackWgt_->setFixedSize(600, 510);
    login_ = new LoginWgt(this);
    remoteWgt_ = new RemoteWgt(this);
    deviceWgt_ = new QWidget(this);
    settingWgt_ = new QWidget(this);

    deviceWgt_->setFixedSize(600, 510);
    settingWgt_->setFixedSize(600, 510);

    BuildDevicePage();
    BuildSettingPage();

    stackWgt_->addWidget(login_);      // 0
    stackWgt_->addWidget(remoteWgt_);  // 1
    stackWgt_->addWidget(deviceWgt_);  // 2
    stackWgt_->addWidget(settingWgt_); // 3

    connect(login_, &LoginWgt::sig_logined, this, [this](const std::string ip, uint16_t port) {
        remoteWgt_->handleLogined(ip, port);
        stackWgt_->setCurrentWidget(remoteWgt_);
        emit sig_pageChanged(1);
    });
    connect(remoteWgt_, &RemoteWgt::sig_deviceListUpdated, this, [this](const QStringList& devices) {
        RebuildDeviceList(devices);
    });
    connect(remoteWgt_, &RemoteWgt::sig_logoutRequested, this, [this]() {
        login_->ResetForLogout();
        stackWgt_->setCurrentWidget(login_);
        emit sig_pageChanged(0);
    });
    connect(remoteWgt_, &RemoteWgt::sig_quitRequested, this, &MainWgt::sig_quitRequested);
    connect(remoteWgt_, &RemoteWgt::sig_consoleClosed, this, &MainWgt::sig_consoleClosed);

    // 启动默认显示登录界面，认证成功后自动切换至远程控制界面
    stackWgt_->setCurrentWidget(login_);
}

void MainWgt::BuildDevicePage()
{
    deviceWgt_->setStyleSheet(
        "QWidget { background-color: #161B24; color: #ECF0F1; font-family: 'Microsoft YaHei UI', sans-serif; }"
        "QLineEdit { background-color: #222938; color: #FFFFFF; border: 1px solid #3B4963; border-radius: 5px; padding: 6px 10px; font-size: 13px; }"
        "QListWidget { background-color: #1D2330; border: 1px solid #2E384D; border-radius: 6px; padding: 4px; font-size: 13px; }"
        "QListWidget::item { padding: 8px 10px; border-radius: 4px; }"
        "QListWidget::item:selected { background-color: #26486B; color: #FFFFFF; }"
        "QListWidget::item:hover { background-color: #273144; }"
        "QPushButton { background-color: #2A3447; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 5px; padding: 7px 14px; font-size: 13px; }"
        "QPushButton:hover { background-color: #364560; }");

    QVBoxLayout* layout = new QVBoxLayout(deviceWgt_);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(12);

    QLabel* title = new QLabel(QStringLiteral("在线设备与快速切换"), deviceWgt_);
    title->setStyleSheet("font-size: 17px; font-weight: bold; color: #20C4BC; background: transparent;");

    deviceStatusLabel_ = new QLabel(QStringLiteral("双击设备可直接切换单画面控制；勾选多台可开启分屏同时控制"), deviceWgt_);
    deviceStatusLabel_->setStyleSheet("font-size: 12px; color: #9FB0C7; background: transparent;");

    QHBoxLayout* addRow = new QHBoxLayout();
    addRow->setSpacing(8);
    addDeviceEdit_ = new QLineEdit(deviceWgt_);
    addDeviceEdit_->setPlaceholderText(QStringLiteral("手动添加设备码（如 robot02）"));
    QPushButton* addBtn = new QPushButton(QStringLiteral("添加"), deviceWgt_);
    QPushButton* refreshBtn = new QPushButton(QStringLiteral("刷新在线设备"), deviceWgt_);
    refreshBtn->setStyleSheet(
        "QPushButton { background-color: #1B6B68; color: #FFFFFF; border: 1px solid #26A69A; border-radius: 5px; padding: 7px 14px; font-size: 13px; }"
        "QPushButton:hover { background-color: #238884; }");

    addRow->addWidget(addDeviceEdit_, 1);
    addRow->addWidget(addBtn);
    addRow->addWidget(refreshBtn);

    deviceListWgt_ = new QListWidget(deviceWgt_);

    QHBoxLayout* btnRow = new QHBoxLayout();
    btnRow->setSpacing(10);
    QPushButton* singleBtn = new QPushButton(QStringLiteral("单画面控制 / 切换"), deviceWgt_);
    singleBtn->setStyleSheet(
        "QPushButton { background-color: #16A085; color: #FFFFFF; border: none; border-radius: 5px; padding: 8px 16px; font-size: 13px; font-weight: bold; }"
        "QPushButton:hover { background-color: #1ABC9C; }");
    QPushButton* multiBtn = new QPushButton(QStringLiteral("多画面分屏控制"), deviceWgt_);
    multiBtn->setStyleSheet(
        "QPushButton { background-color: #2980B9; color: #FFFFFF; border: none; border-radius: 5px; padding: 8px 16px; font-size: 13px; font-weight: bold; }"
        "QPushButton:hover { background-color: #3498DB; }");
    QPushButton* discBtn = new QPushButton(QStringLiteral("断开当前控制"), deviceWgt_);
    discBtn->setStyleSheet(
        "QPushButton { background-color: #7B241C; color: #FFCDD2; border: 1px solid #C0392B; border-radius: 5px; padding: 8px 14px; font-size: 13px; }"
        "QPushButton:hover { background-color: #A93226; color: #FFFFFF; }");

    btnRow->addWidget(singleBtn);
    btnRow->addWidget(multiBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(discBtn);

    layout->addWidget(title);
    layout->addWidget(deviceStatusLabel_);
    layout->addLayout(addRow);
    layout->addWidget(deviceListWgt_, 1);
    layout->addLayout(btnRow);

    auto addManualCode = [this]() {
        const QString code = addDeviceEdit_->text().trimmed();
        if (code.isEmpty()) return;
        if (!manualDevices_.contains(code))
        {
            manualDevices_.append(code);
        }
        addDeviceEdit_->clear();
        RebuildDeviceList(onlineDevices_);
    };
    connect(addBtn, &QPushButton::clicked, this, addManualCode);
    connect(addDeviceEdit_, &QLineEdit::returnPressed, this, addManualCode);
    connect(refreshBtn, &QPushButton::clicked, this, [this]() {
        if (!remoteWgt_->IsLoggedIn())
        {
            deviceStatusLabel_->setText(QStringLiteral("请先登录后再刷新在线设备"));
            return;
        }
        deviceStatusLabel_->setText(QStringLiteral("正在向信令服务器查询在线设备..."));
        remoteWgt_->RefreshDeviceList();
    });
    connect(deviceListWgt_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const QString code = item->data(Qt::UserRole).toString();
        if (!remoteWgt_->IsLoggedIn())
        {
            deviceStatusLabel_->setText(QStringLiteral("请先登录再连接设备"));
            return;
        }
        remoteWgt_->StartSingleRemote(code);
    });
    connect(singleBtn, &QPushButton::clicked, this, [this]() {
        if (!remoteWgt_->IsLoggedIn())
        {
            deviceStatusLabel_->setText(QStringLiteral("请先登录再连接设备"));
            return;
        }
        QString target;
        if (QListWidgetItem* cur = deviceListWgt_->currentItem())
        {
            target = cur->data(Qt::UserRole).toString();
        }
        else
        {
            for (int i = 0; i < deviceListWgt_->count(); ++i)
            {
                if (deviceListWgt_->item(i)->checkState() == Qt::Checked)
                {
                    target = deviceListWgt_->item(i)->data(Qt::UserRole).toString();
                    break;
                }
            }
        }
        if (target.isEmpty())
        {
            deviceStatusLabel_->setText(QStringLiteral("请先选中或勾选一台设备"));
            return;
        }
        remoteWgt_->StartSingleRemote(target);
    });
    connect(multiBtn, &QPushButton::clicked, this, [this]() {
        if (!remoteWgt_->IsLoggedIn())
        {
            deviceStatusLabel_->setText(QStringLiteral("请先登录再开启分屏"));
            return;
        }
        QStringList selected;
        for (int i = 0; i < deviceListWgt_->count(); ++i)
        {
            QListWidgetItem* item = deviceListWgt_->item(i);
            if (item->checkState() == Qt::Checked)
            {
                selected.append(item->data(Qt::UserRole).toString());
            }
        }
        if (selected.isEmpty())
        {
            for (int i = 0; i < deviceListWgt_->count() && i < 4; ++i)
            {
                selected.append(deviceListWgt_->item(i)->data(Qt::UserRole).toString());
            }
        }
        if (selected.size() == 1)
        {
            remoteWgt_->StartSingleRemote(selected.first());
        }
        else if (selected.size() > 1)
        {
            remoteWgt_->StartMultiRemote(selected);
        }
        else
        {
            deviceStatusLabel_->setText(QStringLiteral("当前没有可连接的设备，请先刷新或手动添加"));
        }
    });
    connect(discBtn, &QPushButton::clicked, this, [this]() {
        remoteWgt_->DisconnectRemote();
        deviceStatusLabel_->setText(QStringLiteral("已断开当前远程控制会话"));
    });

    RebuildDeviceList(QStringList());
}

void MainWgt::BuildSettingPage()
{
    settingWgt_->setStyleSheet(
        "QWidget { background-color: #161B24; color: #ECF0F1; font-family: 'Microsoft YaHei UI', sans-serif; }"
        "QPushButton { background-color: #2A3447; color: #F2F4F8; border: 1px solid #3B4963; border-radius: 5px; padding: 8px 16px; font-size: 13px; }"
        "QPushButton:hover { background-color: #364560; }");

    QVBoxLayout* layout = new QVBoxLayout(settingWgt_);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(14);

    QLabel* title = new QLabel(QStringLiteral("系统设置与操作说明"), settingWgt_);
    title->setStyleSheet("font-size: 17px; font-weight: bold; color: #20C4BC;");

    QLabel* recInfo = new QLabel(
        QStringLiteral("本地录像默认目录（F8 免转码 FLV）：\nE:\\Downloads\\GoogleDownloads"),
        settingWgt_);
    recInfo->setStyleSheet(
        "background-color: #1D2330; border: 1px solid #2E384D; border-radius: 6px; padding: 10px 12px; font-size: 13px; color: #D7E3F0;");

    QLabel* keysInfo = new QLabel(
        QStringLiteral(
            "实时遥操作快捷键：\n"
            "  W / A / S / D ：机器人前进 / 左转 / 后退 / 右转\n"
            "  ↑ / ↓ / ← / → ：云台俯仰与水平旋转    L ：锁定/解锁云台\n"
            "  Space ：触发急停    Enter ：解除急停（同步恢复指令流）\n"
            "  F8 ：本地免转码录像    F9 ：看门狗停发测试    F10 ：远端机器人录像\n"
            "  Xbox/XInput 手柄：左摇杆底盘 / 右摇杆云台 / B急停 / Start解除 / LB锁云台 / RB低速\n\n"
            "设备切换与退出：\n"
            "  单画面/多画面窗口顶部栏均支持直接输入或下拉切换设备，点「退出控制」安全断开并返回。"),
        settingWgt_);
    keysInfo->setStyleSheet(
        "background-color: #1D2330; border: 1px solid #2E384D; border-radius: 6px; padding: 12px; font-size: 12px; color: #CBD5E1; line-height: 1.5;");

    QHBoxLayout* btnRow = new QHBoxLayout();
    btnRow->setSpacing(10);
    QPushButton* playBtn = new QPushButton(QStringLiteral("打开本地录像回放"), settingWgt_);
    QPushButton* logoutBtn = new QPushButton(QStringLiteral("退出登录"), settingWgt_);
    QPushButton* quitBtn = new QPushButton(QStringLiteral("退出程序"), settingWgt_);
    quitBtn->setStyleSheet(
        "QPushButton { background-color: #7B241C; color: #FFCDD2; border: 1px solid #C0392B; border-radius: 5px; padding: 8px 16px; font-size: 13px; }"
        "QPushButton:hover { background-color: #A93226; color: #FFFFFF; }");

    btnRow->addWidget(playBtn);
    btnRow->addWidget(logoutBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(quitBtn);

    layout->addWidget(title);
    layout->addWidget(recInfo);
    layout->addWidget(keysInfo, 1);
    layout->addLayout(btnRow);

    connect(playBtn, &QPushButton::clicked, this, [this]() {
        remoteWgt_->OpenPlaybackDialog();
    });
    connect(logoutBtn, &QPushButton::clicked, this, [this]() {
        remoteWgt_->Logout();
    });
    connect(quitBtn, &QPushButton::clicked, this, &MainWgt::sig_quitRequested);
}

void MainWgt::RebuildDeviceList(const QStringList& onlineDevices)
{
    onlineDevices_ = onlineDevices;
    if (!deviceListWgt_) return;

    QStringList checkedCodes;
    for (int i = 0; i < deviceListWgt_->count(); ++i)
    {
        if (deviceListWgt_->item(i)->checkState() == Qt::Checked)
        {
            checkedCodes.append(deviceListWgt_->item(i)->data(Qt::UserRole).toString());
        }
    }

    deviceListWgt_->clear();
    QStringList seen;

    for (const QString& code : onlineDevices_)
    {
        if (code.isEmpty() || seen.contains(code)) continue;
        seen.append(code);
        QListWidgetItem* item = new QListWidgetItem(QString("● [在线]  %1").arg(code), deviceListWgt_);
        item->setData(Qt::UserRole, code);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(checkedCodes.contains(code) ? Qt::Checked : Qt::Unchecked);
        item->setForeground(QColor("#2ECC71"));
    }

    for (const QString& code : manualDevices_)
    {
        if (code.isEmpty() || seen.contains(code)) continue;
        seen.append(code);
        QListWidgetItem* item = new QListWidgetItem(QString("○ [手动]  %1").arg(code), deviceListWgt_);
        item->setData(Qt::UserRole, code);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(checkedCodes.contains(code) ? Qt::Checked : Qt::Unchecked);
        item->setForeground(QColor("#BDC3C7"));
    }

    if (deviceStatusLabel_)
    {
        if (onlineDevices_.isEmpty())
        {
            deviceStatusLabel_->setText(QStringLiteral("当前未检测到在线机器人，可点「刷新在线设备」或手动添加设备码"));
        }
        else
        {
            deviceStatusLabel_->setText(QString("已发现 %1 台在线设备：双击直接切换，勾选多台可开启分屏")
                .arg(onlineDevices_.size()));
        }
    }
}

void MainWgt::Shutdown()
{
    if (remoteWgt_)
    {
        remoteWgt_->Shutdown();
    }
}

void MainWgt::slot_ItemCliked(int index)
{
    QWidget* widget = stackWgt_->widget(index);
    if (widget)
    {
        stackWgt_->setCurrentWidget(widget);
        if (widget == deviceWgt_ && remoteWgt_->IsLoggedIn())
        {
            remoteWgt_->RefreshDeviceList();
        }
    }
}
