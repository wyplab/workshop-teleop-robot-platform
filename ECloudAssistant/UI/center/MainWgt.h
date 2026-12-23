#ifndef MAINWGT_H
#define MAINWGT_H
#include <QWidget>
#include <QStackedWidget>
#include <QListWidget>
#include <QLineEdit>
#include <QLabel>
#include <QStringList>

class LoginWgt;
class RemoteWgt;
class MainWgt : public QWidget
{
    Q_OBJECT
public:
    explicit MainWgt(QWidget *parent = nullptr);
    LoginWgt* GetLoginWgt() const { return login_; }
    RemoteWgt* GetRemoteWgt() const { return remoteWgt_; }
    void Shutdown();

signals:
    void sig_quitRequested();
    void sig_consoleClosed();
    void sig_pageChanged(int pageIndex);

public slots:
    void slot_ItemCliked(int index);

private:
    void BuildDevicePage();
    void BuildSettingPage();
    void RebuildDeviceList(const QStringList& onlineDevices);

private:
    QStackedWidget* stackWgt_;
    LoginWgt* login_;
    RemoteWgt* remoteWgt_;
    QWidget* deviceWgt_;
    QWidget* settingWgt_;

    QListWidget* deviceListWgt_ = nullptr;
    QLineEdit* addDeviceEdit_ = nullptr;
    QLabel* deviceStatusLabel_ = nullptr;
    QStringList onlineDevices_;
    QStringList manualDevices_;
};

#endif // MAINWGT_H
