#pragma once
// Synchronous transport for the test only. Never accepts a configurable host.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
using Handle = SOCKET;
static void closeFd(Handle fd) { closesocket(fd); }
struct Network {
    Network() { WSADATA w{}; CHECK(WSAStartup(MAKEWORD(2,2), &w) == 0); }
    ~Network() { WSACleanup(); }
};
#else
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using Handle = int;
static void closeFd(Handle fd) { close(fd); }
#endif

class Loopback {
public:
    Handle client, server;
    Loopback() {
#ifdef _WIN32
        static Network network;
        int n = sizeof(sockaddr_in);
        DWORD limit = 2000;
#else
        socklen_t n = sizeof(sockaddr_in);
        timeval limit{2,0};
#endif
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        auto listener = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(::bind(listener, reinterpret_cast<sockaddr*>(&addr), n) == 0);
        CHECK(::listen(listener, 1) == 0);
        CHECK(::getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &n) == 0);
        client = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(::connect(client, reinterpret_cast<sockaddr*>(&addr), n) == 0);
        server = ::accept(listener, nullptr, nullptr);
        closeFd(listener);
        CHECK(server != static_cast<Handle>(-1) && server <= 0x7fffffff);
        int one = 1;
        for (auto fd : {server, client}) {
            for (int opt : {SO_RCVTIMEO, SO_SNDTIMEO})
                CHECK(::setsockopt(fd, SOL_SOCKET, opt, reinterpret_cast<const char*>(&limit), sizeof(limit)) == 0);
            CHECK(::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one)) == 0);
        }
    }
    ~Loopback() { closeFd(client); closeFd(server); }
    static void writeAll(Handle fd, const char* p, int n) {
        while (n) {
            int bytes = ::send(fd, p, n, 0);
            CHECK(bytes > 0);
            p += bytes;
            n -= bytes;
        }
    }
    Bytes reply(const char* p, int n) {
        writeAll(server, p, n);
        Bytes result(n);
        int pos = 0;
        while (pos < n) {
            int bytes = ::recv(client, result.data() + pos, n - pos, 0);
            CHECK(bytes > 0);
            pos += bytes;
        }
        return result;
    }
};
static std::map<const TcpConnection*, Loopback*> links;
