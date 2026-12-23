#ifndef LOGINWGT_H
#define LOGINWGT_H
#include <QByteArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTcpSocket>
#include <QWidget>
#include "../../common/teleop_protocol.h"

class LoginWgt : public QWidget
{
    Q_OBJECT
public:
    explicit LoginWgt(QWidget *parent = nullptr);
public slots:
    // 发起完整的 LoadBanceSvr -> LoginSvr 登录流程
    void TriggerLogin();
    void ResetForLogout();
signals:
    void sig_logined(const std::string ip, uint16_t port);
protected slots:
    void ReadData();
    void HandleMessage(const packet_head* data);
protected:
    void HandleRegister(RegisterResult* data);
    void HandleLogin(const packet_head* data);
    void HandleError(const packet_head* data);
    void HandleLoadLogin(const LoginReply* data);
private:
    QLineEdit* acountEdit_;
    QLineEdit* passwordEdit_;
    QPushButton* loginBtn_;
    QLabel* statusLabel_;
private:
    QString ip_;
    uint16_t port_ = 0;
    bool is_login_ = false;
    bool is_connect_ = false;
    QTcpSocket* socket_ = nullptr;
    QByteArray recv_buf_;
};

#endif // LOGINWGT_H
