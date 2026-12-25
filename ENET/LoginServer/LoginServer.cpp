#include "LoginServer.h"
#include "../EdoyunNet/EventLoop.h"
#include "LoginConnection.h"
#include "ORMManager.h"

std::shared_ptr<LoginServer> LoginServer::Create(EventLoop* eventloop)
{
    return Create(eventloop, Config());
}

std::shared_ptr<LoginServer> LoginServer::Create(EventLoop* eventloop, const Config& cfg)
{
    return std::shared_ptr<LoginServer>(new LoginServer(eventloop, cfg));
}

LoginServer::LoginServer(EventLoop* eventloop, const Config& cfg)
    : TcpServer(eventloop)
    , cfg_(cfg)
    , loop_(eventloop)
    , client_(nullptr)
{
    // 启动时预热 ORM（MySQL 或内存回退），避免首次登录阻塞
    ORMManager::GetInstance();

    client_.reset(new TcpClient());
    client_->Create(cfg_.advertise_ip, cfg_.advertise_port);
    if (client_->Connect(cfg_.lb_ip, cfg_.lb_port))
    {
        client_->getMonitorInfo();
    }

    // 定时上报负载并在断线时自动重连 LoadBanceServer
    id_ = loop_->AddTimer([this]() {
        if (!client_) return false;
        if (!client_->IsConnected())
        {
            client_->Create(cfg_.advertise_ip, cfg_.advertise_port);
            client_->Connect(cfg_.lb_ip, cfg_.lb_port);
        }
        if (client_->IsConnected())
        {
            client_->getMonitorInfo();
        }
        return true;
    }, 1000);
}

LoginServer::~LoginServer()
{
    if (id_ != 0 && loop_)
    {
        loop_->RemoveTimer(id_);
    }
}

TcpConnection::Ptr LoginServer::OnConnect(int socket, TaskScheduler* scheduler)
{
    return std::make_shared<LoginConnection>(
        scheduler, socket, cfg_.sig_ip, cfg_.sig_port);
}
