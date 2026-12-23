#ifndef REMOTEMANAGER_H
#define REMOTEMANAGER_H
#include <QStringList>
#include <functional>
#include <memory>
#include "RtmpPushManager.h"
#include "PullerWgt.h"
#include "MultiViewWgt.h"
#include "SigConnection.h"

class RemoteManager : public RtmpPushManager
{
public:
    ~RemoteManager();
    RemoteManager();
    RemoteManager(RemoteManager &&) = delete;
    RemoteManager(const RemoteManager &) = delete;
    RemoteManager &operator=(RemoteManager &&) = delete;
    RemoteManager &operator=(const RemoteManager &) = delete;

public:
    void Init(const QString& sigIp, uint16_t port, const QString& code);
    void RequestDeviceList();
    void StartRemote(const QString& sigIp, uint16_t port, const QString& code);
    void StartMultiRemote(const QString& sigIp, uint16_t port, const QStringList& codes);
    void OpenPlayback(const QString& filePath);
    void DisconnectActiveConsole();
    void Close();

    void SetDeviceListCallback(std::function<void(const QStringList&)> cb) { deviceListCb_ = std::move(cb); }
    void SetConsoleClosedCallback(std::function<void()> cb) { consoleClosedCb_ = std::move(cb); }

protected:
    void HandleStopStream();
    bool HandleStartStream(const QString& streamAddr);

private:
    void DestroyConsoles();

private:
    std::shared_ptr<bool> alive_;
    QString sigIp_;
    uint16_t sigPort_ = 0;
    QString selfCode_;
    QStringList cachedDevices_;

    std::unique_ptr<PullerWgt> pullerWgt_;
    std::unique_ptr<MultiViewWgt> multiViewWgt_;
    std::unique_ptr<EventLoop> event_loop_;
    std::shared_ptr<SigConnection> sig_conn_;

    std::function<void(const QStringList&)> deviceListCb_;
    std::function<void()> consoleClosedCb_;
};
#endif // REMOTEMANAGER_H
