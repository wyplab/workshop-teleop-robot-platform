#include "LoginWgt.h"
#include <QVBoxLayout>
#include "StyleLoader.h"
#include <QDateTime>
#include <QDebug>

namespace
{
    uint64_t GetTimeStamp()
    {
        return static_cast<uint64_t>(QDateTime::currentDateTime().toSecsSinceEpoch());
    }
}

LoginWgt::LoginWgt(QWidget *parent)
    : QWidget{parent}
{
    setWindowFlag(Qt::FramelessWindowHint);
    setAttribute(Qt::WA_StyledBackground);
    setFixedSize(600, 510);

    acountEdit_ = new QLineEdit(this);
    passwordEdit_ = new QLineEdit(this);
    acountEdit_->setText("17378161017");
    passwordEdit_->setText("12345678");

    loginBtn_ = new QPushButton(QStringLiteral("登录"), this);
    statusLabel_ = new QLabel(QStringLiteral("点击登录以接入负载均衡与信令服务"), this);
    statusLabel_->setAlignment(Qt::AlignCenter);
    statusLabel_->setStyleSheet("QLabel { color: #BDC3C7; font-size: 13px; background: transparent; }");

    socket_ = new QTcpSocket(this);
    connect(socket_, &QTcpSocket::readyRead, this, &LoginWgt::ReadData);
    connect(loginBtn_, &QPushButton::clicked, this, &LoginWgt::TriggerLogin);

    this->setObjectName("Loginer");
    acountEdit_->setObjectName("AcountEdit");
    passwordEdit_->setObjectName("PasswdEdit");
    loginBtn_->setObjectName("login_Btn");

    acountEdit_->setPlaceholderText(QStringLiteral("请输入账号"));
    passwordEdit_->setPlaceholderText(QStringLiteral("请输入密码"));
    passwordEdit_->setEchoMode(QLineEdit::Password);

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addStretch(3);
    layout->addWidget(acountEdit_, 0, Qt::AlignCenter);
    layout->addSpacing(24);
    layout->addWidget(passwordEdit_, 0, Qt::AlignCenter);
    layout->addSpacing(18);
    layout->addWidget(loginBtn_, 0, Qt::AlignCenter);
    layout->addSpacing(12);
    layout->addWidget(statusLabel_, 0, Qt::AlignCenter);
    layout->addStretch(2);

    StyleLoader::getInstance()->loadStyle(":/UI/brown/main.css", this);
}

void LoginWgt::TriggerLogin()
{
    const QString lbHost = qEnvironmentVariable("ECLOUD_LB_HOST", "127.0.0.1");
    const int envPort = qEnvironmentVariableIntValue("ECLOUD_LB_PORT");
    const uint16_t lbPort = static_cast<uint16_t>(envPort > 0 ? envPort : 8523);

    recv_buf_.clear();
    is_login_ = false;
    is_connect_ = false;
    socket_->abort();

    statusLabel_->setText(QString("正在连接负载均衡 %1:%2 ...").arg(lbHost).arg(lbPort));
    statusLabel_->setStyleSheet("QLabel { color: #3498DB; font-size: 13px; background: transparent; }");

    socket_->connectToHost(lbHost, lbPort);
    if (!socket_->waitForConnected(2000))
    {
        qWarning() << "[Login] 连接负载均衡失败:" << lbHost << lbPort << socket_->errorString();
        statusLabel_->setText(QString("连接负载均衡失败: %1").arg(socket_->errorString()));
        statusLabel_->setStyleSheet("QLabel { color: #E74C3C; font-size: 13px; background: transparent; }");
        return;
    }

    is_connect_ = true;
    Login_Info info;
    info.timestamp = GetTimeStamp();
    socket_->write(reinterpret_cast<const char*>(&info), info.len);
    socket_->flush();
    qDebug() << "[Login] 已连接负载均衡并请求登录节点:" << lbHost << lbPort;
}

void LoginWgt::ResetForLogout()
{
    recv_buf_.clear();
    is_login_ = false;
    is_connect_ = false;
    if (socket_)
    {
        socket_->abort();
    }
    statusLabel_->setText(QStringLiteral("已退出登录，可重新点击登录接入服务"));
    statusLabel_->setStyleSheet("QLabel { color: #F39C12; font-size: 13px; background: transparent; }");
}

void LoginWgt::ReadData()
{
    recv_buf_.append(socket_->readAll());

    // 显式 TCP 粘包/拆包帧循环：检查包头与完整包长
    while (static_cast<size_t>(recv_buf_.size()) >= sizeof(packet_head))
    {
        const packet_head* head = reinterpret_cast<const packet_head*>(recv_buf_.constData());
        if (head->len < sizeof(packet_head))
        {
            qWarning() << "[Login] 非法包头长度:" << head->len;
            recv_buf_.clear();
            break;
        }
        if (recv_buf_.size() < head->len)
        {
            break; // 半包，等待后续字节
        }

        // 拷贝出独立帧再消费，避免 HandleLoadLogin 内清空 recv_buf_ 造成悬空指针
        QByteArray frame = recv_buf_.left(head->len);
        recv_buf_.remove(0, head->len);
        HandleMessage(reinterpret_cast<const packet_head*>(frame.constData()));
    }
}

void LoginWgt::HandleMessage(const packet_head *data)
{
    switch (data->cmd)
    {
    case Login:
        HandleLogin(data);
        break;
    case Register:
        if (data->len >= sizeof(RegisterResult))
        {
            HandleRegister(const_cast<RegisterResult*>(reinterpret_cast<const RegisterResult*>(data)));
        }
        break;
    case CMD_ERROR:
        HandleError(data);
        break;
    default:
        qWarning() << "[Login] 未知命令字:" << data->cmd;
        break;
    }
}

void LoginWgt::HandleRegister(RegisterResult *data)
{
    qDebug() << "[Login] 注册返回 resultCode=" << data->resultCode;
}

void LoginWgt::HandleLogin(const packet_head *data)
{
    // 登录有两个回应：
    // 1) LoadBanceServer 返回 LoginReply（登录服务器 IP/Port）
    // 2) LoginServer 返回 LoginResult（认证结果与信令服务器 IP/Port）
    if (is_login_)
    {
        if (data->len < sizeof(LoginResult))
        {
            return;
        }
        const LoginResult* res = reinterpret_cast<const LoginResult*>(data);
        if (res->resultCode == SUCCESSFUL)
        {
            const std::string sigserver = res->GetIp();
            qDebug() << "[Login] 登录认证成功 -> SigServer:" << sigserver.c_str() << "port:" << res->port;
            statusLabel_->setText(QString("登录成功 -> 信令 %1:%2").arg(QString::fromStdString(sigserver)).arg(res->port));
            statusLabel_->setStyleSheet("QLabel { color: #2ECC71; font-size: 13px; background: transparent; }");
            emit sig_logined(sigserver, res->port);
        }
        else
        {
            qWarning() << "[Login] 登录认证失败 resultCode=" << res->resultCode;
            statusLabel_->setText(QString("登录失败 (code=%1)").arg(static_cast<int>(res->resultCode)));
            statusLabel_->setStyleSheet("QLabel { color: #E74C3C; font-size: 13px; background: transparent; }");
        }
    }
    else
    {
        if (data->len < sizeof(LoginReply))
        {
            return;
        }
        HandleLoadLogin(reinterpret_cast<const LoginReply*>(data));
    }
}

void LoginWgt::HandleError(const packet_head *data)
{
    Q_UNUSED(data);
    qWarning() << "[Login] 服务端返回 ERROR（无可用节点或请求超时）";
    statusLabel_->setText(QStringLiteral("服务端返回错误（无可用登录节点或超时）"));
    statusLabel_->setStyleSheet("QLabel { color: #E74C3C; font-size: 13px; background: transparent; }");
}

void LoginWgt::HandleLoadLogin(const LoginReply *data)
{
    ip_ = QString::fromStdString(data->GetIp());
    port_ = data->port;
    qDebug() << "[Login] 负载均衡分配 LoginServer:" << ip_ << "port:" << port_;

    statusLabel_->setText(QString("正在认证登录 %1:%2 ...").arg(ip_).arg(port_));

    // 必须使用 abort() 彻底重置套接字与缓冲再连下一跳 LoginServer
    socket_->abort();
    recv_buf_.clear();
    is_connect_ = false;

    socket_->connectToHost(ip_, port_);
    if (!socket_->waitForConnected(2000))
    {
        qWarning() << "[Login] 连接 LoginServer 失败:" << ip_ << port_ << socket_->errorString();
        statusLabel_->setText(QString("连接登录服务器失败: %1").arg(socket_->errorString()));
        statusLabel_->setStyleSheet("QLabel { color: #E74C3C; font-size: 13px; background: transparent; }");
        return;
    }

    is_connect_ = true;
    is_login_ = true;

    UserLogin login;
    login.SetCode("345");
    login.SetCount(acountEdit_->text().toStdString());
    login.SetPasswd(passwordEdit_->text().toStdString());
    login.timestamp = GetTimeStamp();
    socket_->write(reinterpret_cast<const char*>(&login), login.len);
    socket_->flush();
    qDebug() << "[Login] 已发送 UserLogin code=345 account=" << acountEdit_->text();
}
