#ifndef REMOTEWGT_H
#define REMOTEWGT_H
#include <QLabel>
#include <QLineEdit>
#include <QWidget>
#include <QPushButton>
#include <QStringList>
#include "RemoteManager.h"

class RemoteWgt : public QWidget
{
    Q_OBJECT
public:
    explicit RemoteWgt(QWidget *parent = nullptr);
    void SetRemoteCode(const QString& code);
    void TriggerStartRemote();
    void StartSingleRemote(const QString& code);
    void StartMultiRemote(const QStringList& codes);
    void DisconnectRemote();
    void RefreshDeviceList();
    void OpenPlaybackDialog();
    void Logout();
    void Shutdown();
    bool IsLoggedIn() const { return !ip_.isEmpty() && port_ != 0; }
    QStringList GetOnlineDevices() const { return onlineDevices_; }

signals:
    void sig_deviceListUpdated(const QStringList& devices);
    void sig_logoutRequested();
    void sig_quitRequested();
    void sig_consoleClosed();

public slots:
    void handleLogined(const std::string ip, uint16_t port);

private:
    QString ip_ = "";
    uint16_t port_ = 0;
    QStringList onlineDevices_;
    QLineEdit* selfCodeEdit_;
    QLineEdit* rmoteCodeEdit_;
    QPushButton* startRmoteBtn_;
    QPushButton* playbackBtn_;
    QPushButton* disconnectBtn_;
    QPushButton* logoutBtn_;
    QPushButton* quitBtn_;
    QLabel* statusLabel_;
    QLabel* onlineHintLabel_;
    std::unique_ptr<RemoteManager> manager_;
};

#endif // REMOTEWGT_H
