#include "RobotSigClient.h"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ctime>
#include <cstring>

int RobotSigClient::ConnectTcp(const std::string& ip, uint16_t port)
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0)
    {
        return -1;
    }

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if(::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) <= 0)
    {
        ::close(fd);
        return -1;
    }

    if(::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
    {
        ::close(fd);
        return -1;
    }
    return fd;
}

std::string RobotSigClient::RecordTimestamp(const std::string& directory)
{
    ::mkdir(directory.c_str(), 0755);
    std::time_t now = std::time(nullptr);
    std::tm tmBuf;
    localtime_r(&now, &tmBuf);
    char ts[32] = {0};
    std::strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tmBuf);
    return ts;
}
