#include "LoginConnection.h"
#include "ORMManager.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define TIMEOUT 60

LoginConnection::LoginConnection(TaskScheduler* scheduler,
                                 int socket,
                                 const std::string& sigIp,
                                 uint16_t sigPort)
    : TcpConnection(scheduler, socket)
    , sig_ip_(sigIp)
    , sig_port_(sigPort)
{
    this->SetReadCallback([this](std::shared_ptr<TcpConnection>, BufferReader& buffer) {
        return this->OnRead(buffer);
    });
}

LoginConnection::~LoginConnection()
{
    Clear();
}

bool LoginConnection::OnRead(BufferReader& buffer)
{
    while (buffer.ReadableBytes() >= sizeof(packet_head))
    {
        if (!HandleMessage(buffer))
        {
            break;
        }
    }
    return true;
}

bool LoginConnection::HandleMessage(BufferReader& buffer)
{
    if (buffer.ReadableBytes() < sizeof(packet_head))
    {
        return false;
    }

    const packet_head* head = reinterpret_cast<const packet_head*>(buffer.Peek());
    if (head->len < sizeof(packet_head))
    {
        printf("[LoginConn] illegal len=%u\n", head->len);
        return false;
    }
    if (buffer.ReadableBytes() < head->len)
    {
        return false; // 半包
    }

    switch (head->cmd)
    {
    case Login:
        if (head->len >= sizeof(UserLogin))
            HandleLogin(head);
        break;
    case Register:
        if (head->len >= sizeof(UserRegister))
            HandleRegister(head);
        break;
    case Destroy:
        if (head->len >= sizeof(UserDestroy))
            HandleDestory(head);
        break;
    default:
        break;
    }

    buffer.Retrieve(head->len);
    return true;
}

bool LoginConnection::IsTimeout(uint64_t timestamp)
{
    auto now = std::chrono::system_clock::now();
    int64_t nowTimestamp =
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();

    int64_t diff = nowTimestamp - static_cast<int64_t>(timestamp);
    if (diff < 0) diff = -diff;
    return diff > TIMEOUT;
}

void LoginConnection::Clear()
{
}

void LoginConnection::HandleRegister(const packet_head* data)
{
    RegisterResult reply;
    const UserRegister* req = reinterpret_cast<const UserRegister*>(data);

    if (IsTimeout(req->timestamp))
    {
        reply.resultCode = REQUEST_TIMEOUT;
        this->Send(reinterpret_cast<const char*>(&reply), reply.len);
        return;
    }

    UserRecord existing;
    std::string code = req->GetCode();
    if (!ORMManager::GetInstance()->FindUser(code, existing))
    {
        bool ok = ORMManager::GetInstance()->UserRegister(
            req->GetName(), req->GetCount(), req->GetPasswd(), code, sig_ip_);
        reply.resultCode = ok ? SUCCESSFUL : SERVER_ERROR;
    }
    else
    {
        reply.resultCode = ALREADY_REGISTERED;
    }

    this->Send(reinterpret_cast<const char*>(&reply), reply.len);
}

void LoginConnection::HandleLogin(const packet_head* data)
{
    LoginResult reply;
    const UserLogin* req = reinterpret_cast<const UserLogin*>(data);

    if (IsTimeout(req->timestamp))
    {
        reply.resultCode = REQUEST_TIMEOUT;
        this->Send(reinterpret_cast<const char*>(&reply), reply.len);
        return;
    }

    std::string code = req->GetCode();
    std::string account = req->GetCount();
    std::string passwd = req->GetPasswd();

    UserRecord rec;
    if (!ORMManager::GetInstance()->FindUser(code, rec))
    {
        reply.resultCode = USER_DISAPPEAR;
        printf("[LoginConn] login failed: code=%s not found\n", code.c_str());
    }
    else if (!rec.password.empty() && passwd != rec.password)
    {
        reply.resultCode = VERIFICATION_FAILED;
        printf("[LoginConn] login failed: code=%s wrong password\n", code.c_str());
    }
    else if (!rec.account.empty() && !account.empty() && account != rec.account)
    {
        reply.resultCode = VERIFICATION_FAILED;
        printf("[LoginConn] login failed: code=%s wrong account\n", code.c_str());
    }
    else
    {
        reply.resultCode = SUCCESSFUL;
        reply.SetIp(sig_ip_);
        reply.port = sig_port_;

        auto now = std::chrono::system_clock::now();
        long nowTimestamp = static_cast<long>(
            std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count());
        ORMManager::GetInstance()->UpdateUserLogin(code, 1, nowTimestamp, sig_ip_);

        printf("[LoginConn] login OK: code=%s account=%s -> sig=%s:%u\n",
               code.c_str(), account.c_str(), sig_ip_.c_str(), sig_port_);
    }

    this->Send(reinterpret_cast<const char*>(&reply), reply.len);
}

void LoginConnection::HandleDestory(const packet_head* data)
{
    const UserDestroy* destory = reinterpret_cast<const UserDestroy*>(data);
    ORMManager::GetInstance()->UserDestroy(destory->GetCode());
}
