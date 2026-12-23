#include "LoadBanceConnection.h"
#include <chrono>
#include <cstdlib>
#include <cstdio>

#define TIMEOUT 60

LoadBanceConnection::LoadBanceConnection(std::shared_ptr<LoadBanceServer> loadbance_server,
                                         TaskScheduler *task_scheduler,
                                         int sockfd)
    : TcpConnection(task_scheduler, sockfd)
    , socket_(sockfd)
    , loadbance_server_(loadbance_server)
{
    this->SetReadCallback([this](std::shared_ptr<TcpConnection>, BufferReader& buffer) {
        return this->OnRead(buffer);
    });

    this->SetDisConnectCallback([this](std::shared_ptr<TcpConnection>) {
        this->DisConnection();
    });
}

LoadBanceConnection::~LoadBanceConnection()
{
}

void LoadBanceConnection::DisConnection()
{
    auto server = loadbance_server_.lock();
    if(server)
    {
        server->RemoveMonitor(socket_);
    }
}

bool LoadBanceConnection::OnRead(BufferReader &buffer)
{
    // 循环处理所有完整包，避免粘包时后续包被压在缓冲里不处理
    while(buffer.ReadableBytes() >= sizeof(packet_head))
    {
        if(!HandleMessage(buffer))
        {
            break;
        }
    }
    return true;
}

bool LoadBanceConnection::IsTimeout(uint64_t timestamp)
{
    auto now = std::chrono::system_clock::now();
    int64_t nowTimestamp =
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();

    int64_t diff = nowTimestamp - static_cast<int64_t>(timestamp);
    if(diff < 0)
    {
        diff = -diff;
    }
    return diff > TIMEOUT;
}

bool LoadBanceConnection::HandleMessage(BufferReader &buffer)
{
    if(buffer.ReadableBytes() < sizeof(packet_head))
    {
        return false;
    }

    const packet_head* head = reinterpret_cast<const packet_head*>(buffer.Peek());

    if(head->len < sizeof(packet_head))
    {
        printf("cmd error: illegal len=%u\n", head->len);
        return false;
    }
    if(buffer.ReadableBytes() < head->len)
    {
        return false;   // 半包
    }

    switch(head->cmd)
    {
    case Login:
        HnadleLogin(buffer);
        break;
    case Monitor:
        HandleMinoterInfo(buffer);
        break;
    default:
        printf("cmd error\n");
        break;
    }

    buffer.Retrieve(head->len);
    return true;
}

void LoadBanceConnection::HnadleLogin(BufferReader &buffer)
{
    LoginReply reply;
    const Login_Info* info = reinterpret_cast<const Login_Info*>(buffer.Peek());

    if(IsTimeout(info->timestamp))
    {
        printf("IsTimeout\n");
        reply.cmd = CMD_ERROR;
        Send((const char*)&reply, reply.len);
        return;
    }

    auto server = loadbance_server_.lock();
    if(!server)
    {
        printf("!server\n");
        reply.cmd = CMD_ERROR;
        Send((const char*)&reply, reply.len);
        return;
    }

    Monitor_body best = server->GetMonitorInfo();
    if(best.port == 0)
    {
        // 没有任何节点上报过资源，视为失败
        printf("no available node\n");
        reply.cmd = CMD_ERROR;
    }
    else
    {
        reply.ip = best.ip;
        reply.port = best.port;
    }

    Send((const char*)&reply, reply.len);
}

void LoadBanceConnection::HandleMinoterInfo(BufferReader &buffer)
{
    const Monitor_body* body = reinterpret_cast<const Monitor_body*>(buffer.Peek());

    auto server = loadbance_server_.lock();
    if(server)
    {
        // 按值拷贝进服务端，不能保存指向读缓冲的裸指针
        server->UpdateMonitor(socket_, *body);
    }
}
