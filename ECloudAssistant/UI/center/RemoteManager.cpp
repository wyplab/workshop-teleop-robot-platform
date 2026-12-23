#include "RemoteManager.h"
#include <QTimer>
#include <QDebug>

RemoteManager::~RemoteManager()
{
    if (alive_)
    {
        *alive_ = false;
    }
    Close();
}

RemoteManager::RemoteManager()
    : alive_(std::make_shared<bool>(true))
    , pullerWgt_(nullptr)
    , multiViewWgt_(nullptr)
    , event_loop_(nullptr)
    , sig_conn_(nullptr)
{
    event_loop_.reset(new EventLoop(2));
}

void RemoteManager::Init(const QString &sigIp, uint16_t port, const QString& code)
{
    if (sig_conn_)
    {
        sig_conn_->SetStopStreamCallBack([]() {});
        sig_conn_->SetStartStreamCallBack([](const QString&) { return false; });
        sig_conn_->SetDeviceListCallBack(nullptr);
        if (!sig_conn_->IsClosed())
        {
            sig_conn_->DisConnect();
        }
        sig_conn_.reset();
    }

    sigIp_ = sigIp;
    sigPort_ = port;
    selfCode_ = code;

    TcpSocket tcp_socket;
    if (tcp_socket.Create() == -1)
    {
        qDebug() << "[RemoteManager] 创建套接字失败";
        return;
    }
    if (!tcp_socket.Connect(sigIp.toStdString(), port))
    {
        qDebug() << "[RemoteManager] 连接信令服务器失败:" << sigIp << port;
        return;
    }
    qDebug() << "[RemoteManager] 已注册至信令服务器:" << sigIp << port << "selfCode=" << code;

    int fd = tcp_socket.Release();
    sig_conn_.reset(new SigConnection(event_loop_->GetTaskSchduler().get(), fd, code,
                                      SigConnection::CONTROLLED, false));
    sig_conn_->SetStopStreamCallBack([this]() {
        this->HandleStopStream();
    });
    sig_conn_->SetStartStreamCallBack([this](const QString& streamAddr) {
        return this->HandleStartStream(streamAddr);
    });
    std::shared_ptr<bool> alive = alive_;
    sig_conn_->SetDeviceListCallBack([this, alive](const QStringList& rawDevices) {
        if (!alive || !(*alive)) return;
        QStringList filtered;
        for (const QString& d : rawDevices)
        {
            if (!d.isEmpty() && d != selfCode_)
            {
                filtered.append(d);
            }
        }
        cachedDevices_ = filtered;
        if (deviceListCb_)
        {
            deviceListCb_(filtered);
        }
    });
    sig_conn_->Start();
    sig_conn_->SendListDevices();
}

void RemoteManager::RequestDeviceList()
{
    if (sig_conn_ && !sig_conn_->IsClosed())
    {
        sig_conn_->SendListDevices();
    }
}

void RemoteManager::DestroyConsoles()
{
    if (pullerWgt_)
    {
        QObject::disconnect(pullerWgt_.get(), &PullerWgt::sig_switchToMulti, nullptr, nullptr);
        QObject::disconnect(pullerWgt_.get(), &PullerWgt::sig_exitRequested, nullptr, nullptr);
        if (pullerWgt_->Player())
        {
            pullerWgt_->Player()->Disconnect();
        }
        pullerWgt_->hide();
        pullerWgt_.reset();
    }
    if (multiViewWgt_)
    {
        QObject::disconnect(multiViewWgt_.get(), &MultiViewWgt::sig_switchToSingle, nullptr, nullptr);
        QObject::disconnect(multiViewWgt_.get(), &MultiViewWgt::sig_exitRequested, nullptr, nullptr);
        multiViewWgt_->CloseAllTiles();
        multiViewWgt_->hide();
        multiViewWgt_.reset();
    }
}

void RemoteManager::DisconnectActiveConsole()
{
    DestroyConsoles();
    qDebug() << "[RemoteManager] 已断开当前远程控制会话";
}

void RemoteManager::StartRemote(const QString &sigIp, uint16_t port, const QString &code)
{
    sigIp_ = sigIp;
    sigPort_ = port;
    DestroyConsoles();

    pullerWgt_.reset(new PullerWgt(event_loop_.get(), nullptr));
    pullerWgt_->SetExcludedDeviceCode(selfCode_);
    if (!cachedDevices_.isEmpty())
    {
        pullerWgt_->SetAvailableDevices(cachedDevices_);
    }

    std::shared_ptr<bool> alive = alive_;
    QObject::connect(pullerWgt_.get(), &PullerWgt::sig_switchToMulti, [this, alive](const QStringList& codes) {
        QTimer::singleShot(0, [this, alive, codes]() {
            if (!alive || !(*alive)) return;
            StartMultiRemote(sigIp_, sigPort_, codes);
        });
    });
    QObject::connect(pullerWgt_.get(), &PullerWgt::sig_exitRequested, [this, alive]() {
        QTimer::singleShot(0, [this, alive]() {
            if (!alive || !(*alive)) return;
            DestroyConsoles();
            if (consoleClosedCb_) consoleClosedCb_();
        });
    });

    pullerWgt_->show();
    pullerWgt_->raise();
    pullerWgt_->activateWindow();
    if (!pullerWgt_->Connect(sigIp, port, code))
    {
        qWarning() << "[RemoteManager] 远程连接失败:" << sigIp << port << code;
        return;
    }
    qDebug() << "[RemoteManager] 单画面遥操作已启动:" << sigIp << port << "target=" << code;
}

void RemoteManager::StartMultiRemote(const QString &sigIp, uint16_t port, const QStringList &codes)
{
    sigIp_ = sigIp;
    sigPort_ = port;
    DestroyConsoles();

    multiViewWgt_.reset(new MultiViewWgt(event_loop_.get(), nullptr));

    std::shared_ptr<bool> alive = alive_;
    QObject::connect(multiViewWgt_.get(), &MultiViewWgt::sig_switchToSingle, [this, alive](const QString& code) {
        QTimer::singleShot(0, [this, alive, code]() {
            if (!alive || !(*alive)) return;
            StartRemote(sigIp_, sigPort_, code);
        });
    });
    QObject::connect(multiViewWgt_.get(), &MultiViewWgt::sig_exitRequested, [this, alive]() {
        QTimer::singleShot(0, [this, alive]() {
            if (!alive || !(*alive)) return;
            DestroyConsoles();
            if (consoleClosedCb_) consoleClosedCb_();
        });
    });

    multiViewWgt_->show();
    multiViewWgt_->raise();
    multiViewWgt_->activateWindow();
    if (!multiViewWgt_->OpenRobots(sigIp, port, codes))
    {
        qWarning() << "[RemoteManager] 多画面远程连接失败:" << sigIp << port << codes;
        return;
    }
    qDebug() << "[RemoteManager] 多画面遥操作已启动:" << sigIp << port << "targets=" << codes;
}

void RemoteManager::OpenPlayback(const QString& filePath)
{
    if (filePath.isEmpty())
    {
        return;
    }
    DestroyConsoles();

    pullerWgt_.reset(new PullerWgt(event_loop_.get(), nullptr));
    std::shared_ptr<bool> alive = alive_;
    QObject::connect(pullerWgt_.get(), &PullerWgt::sig_exitRequested, [this, alive]() {
        QTimer::singleShot(0, [this, alive]() {
            if (!alive || !(*alive)) return;
            DestroyConsoles();
            if (consoleClosedCb_) consoleClosedCb_();
        });
    });

    pullerWgt_->show();
    pullerWgt_->raise();
    pullerWgt_->activateWindow();
    pullerWgt_->Open(filePath);
    qDebug() << "[RemoteManager] 启动本地录像回放:" << filePath;
}

void RemoteManager::HandleStopStream()
{
    RtmpPushManager::Close();
}

bool RemoteManager::HandleStartStream(const QString &streamAddr)
{
    qDebug() << "[RemoteManager] 收到推流指令:" << streamAddr;
    return this->Open(streamAddr);
}

void RemoteManager::Close()
{
    DestroyConsoles();
    if (sig_conn_ && sig_conn_->isPusher())
    {
        RtmpPushManager::Close();
    }
    if (sig_conn_)
    {
        sig_conn_->SetStopStreamCallBack([]() {});
        sig_conn_->SetStartStreamCallBack([](const QString&) { return false; });
        sig_conn_->SetDeviceListCallBack(nullptr);
        if (!sig_conn_->IsClosed())
        {
            sig_conn_->DisConnect();
        }
        sig_conn_.reset();
    }
    cachedDevices_.clear();
}
