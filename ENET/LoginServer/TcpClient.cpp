#include "TcpClient.h"
#include <arpa/inet.h>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

TcpClient::TcpClient()
    : file_(nullptr)
    , isConnect_(false)
    , sockfd_(-1)
{
    std::memset(&info_, 0, sizeof(info_));
}

void TcpClient::Create(const std::string& advertiseIp, uint16_t advertisePort)
{
    Close();
    file_ = std::fopen("/proc/meminfo", "r");
    if (!file_)
    {
        printf("[LoginMonitor] open /proc/meminfo failed\n");
    }
    std::memset(&info_, 0, sizeof(info_));
    sysinfo(&info_);

    sockfd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    Monitor_info_.SetIp(advertiseIp);
    Monitor_info_.port = advertisePort;
}

bool TcpClient::Connect(const std::string& ip, uint16_t port)
{
    if (sockfd_ < 0)
    {
        return false;
    }

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = ::inet_addr(ip.c_str());

    if (::connect(sockfd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == -1)
    {
        printf("[LoginMonitor] connect LoadBance %s:%u failed\n", ip.c_str(), port);
        return false;
    }
    isConnect_ = true;
    printf("[LoginMonitor] connected LoadBance %s:%u (advertise %s:%u)\n",
           ip.c_str(), port, Monitor_info_.GetIp().c_str(), Monitor_info_.port);
    return true;
}

void TcpClient::Close()
{
    isConnect_ = false;
    if (file_)
    {
        std::fclose(file_);
        file_ = nullptr;
    }
    if (sockfd_ >= 0)
    {
        ::close(sockfd_);
        sockfd_ = -1;
    }
}

TcpClient::~TcpClient()
{
    Close();
}

void TcpClient::getMonitorInfo()
{
    if (!isConnect_)
    {
        return;
    }
    get_mem_usage();
}

void TcpClient::get_mem_usage()
{
    int avimem = 0;
    if (file_)
    {
        std::rewind(file_);
        size_t cap = 0;
        char* line = nullptr;
        ssize_t nread = 0;
        while ((nread = ::getline(&line, &cap, file_)) != -1)
        {
            if (std::strstr(line, "MemAvailable") != nullptr)
            {
                std::sscanf(line, "%*s %d", &avimem);
                break;
            }
        }
        std::free(line);
    }

    double totalKb = static_cast<double>(info_.totalram) / 1024.0;
    double memPct = (totalKb > 0.0 && avimem > 0) ? ((totalKb - avimem) * 100.0 / totalKb) : 20.0;
    if (memPct < 0.0) memPct = 0.0;
    if (memPct > 100.0) memPct = 100.0;

    Monitor_info_.mem = static_cast<uint8_t>(memPct);
    Send(reinterpret_cast<const uint8_t*>(&Monitor_info_), Monitor_info_.len);
}

void TcpClient::Send(const uint8_t* data, uint32_t size)
{
    uint32_t index = 0;
    while (index < size)
    {
        ssize_t len = ::send(sockfd_, data + index, size - index, 0);
        if (len <= 0)
        {
            isConnect_ = false;
            break;
        }
        index += static_cast<uint32_t>(len);
    }
}
