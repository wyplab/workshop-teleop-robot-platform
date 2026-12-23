// reactor_demo.cpp — 第四章离线实验：用客户端网络库（ECloudAssistant/Net）在 Windows
// 上构建一个真实运行的 mini-Reactor，验证半包等待、粘包拆帧、非法长度断连、
// 服务端主动关闭、存量连接与新连接、定时器、跨线程投递和 BufferReader 读写游标。
//
// 只使用标准库与 winsock2，不依赖 Qt；两份网络库中客户端这份能在 Windows 编译，
// Linux 侧 EdoyunNet 使用 epoll/eventfd，逻辑对照见正文，不在本实验范围。
//
// 编译与运行命令见 04-TCP字节流与Reactor.md 第 6 节。

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "../../ECloudAssistant/Net/EventLoop.h"
#include "../../ECloudAssistant/Net/TcpServer.h"
#include "../../ECloudAssistant/Net/BufferReader.h"
#include "../../ECloudAssistant/Net/BufferWriter.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#error 本实验按客户端库的 Windows 分支编写
#endif

static int g_failures = 0;
#define CHECK(cond) do { \
    if (!(cond)) { std::printf("  FAIL line %d: %s\n", __LINE__, #cond); ++g_failures; } \
} while (0)

static bool WaitFor(const std::function<bool()>& pred, int timeout_ms)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

// ---- 帧格式：与信令 packet_head 同构 —— 2 字节 BE 长度（整包）+ 2 字节 BE 命令 ----
static void PutHead(char* p, uint16_t len, uint16_t cmd)
{
    WriteUint16BE(p, len);
    WriteUint16BE(p + 2, cmd);
}

static const uint16_t kCmdEcho  = 0x00A1;   // 客户端 → 服务端

// ---- 测试一~五共用：长度前缀拆帧服务器（循环骨架与 SigConnection::OnRead 一致）----
class FramingServer : public TcpServer
{
public:
    FramingServer(EventLoop* loop) : TcpServer(loop), loop_(loop) {}

    std::atomic<int> frames{0};
    std::atomic<int> half_waits{0};
    std::atomic<int> sticky_max{0};
    std::atomic<int> protocol_errors{0};

    // 主线程拿最近一条连接做服务端主动断开；weak_ptr 不延长连接寿命
    TcpConnection::Ptr TakeLastConn()
    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        return last_conn_.lock();
    }

protected:
    TcpConnection::Ptr OnConnect(int fd) override
    {
        TcpConnection::Ptr conn =
            std::make_shared<TcpConnection>(loop_->GetTaskSchduler().get(), fd);
        {
            std::lock_guard<std::mutex> lock(conn_mutex_);
            last_conn_ = conn;
        }
        // 客户端库的 TcpConnection 在构造函数里就已注册到调度器（服务器版挪到了
        // StartReading）。本实验仅一个调度线程，不能验证跨线程注册时序。
        conn->SetReadCallback([this](TcpConnection::Ptr c, BufferReader& buf) {
            return this->ParseFrames(c, buf);
        });
        return conn;
    }

    bool ParseFrames(TcpConnection::Ptr conn, BufferReader& buf)
    {
        int parsed_here = 0;
        while (buf.ReadableBytes() >= 4)
        {
            uint16_t len = ReadUint16BE(buf.Peek());
            if (len < 4)
            {
                // 声明长度装不下包头：与 SigConnection::HandleMessage 的
                // head->len < sizeof(packet_head) 防护对应，返回 false 触发 Close
                ++protocol_errors;
                return false;
            }
            if (buf.ReadableBytes() < len)
            {
                ++half_waits;           // 半包：不消费，等下一次可读事件
                break; // 已拆出的完整帧也要计入本次统计
            }
            std::string frame(buf.Peek(), len);
            buf.Retrieve(len);
            if (static_cast<uint8_t>(frame[3]) == 0xA1)
            {
                std::string out;
                out.resize(6);
                PutHead(&out[0], 6, 0x00A2);
                out[4] = 'O';
                out[5] = 'K';
                conn->Send(out.data(), static_cast<uint32_t>(out.size()));
            }
            ++parsed_here;
        }
        if (parsed_here > sticky_max.load())
        {
            sticky_max = parsed_here;   // 单客户端顺序发，不做原子最大值竞态处理
        }
        frames += parsed_here;
        return true;
    }

private:
    EventLoop* loop_ = nullptr;
    std::mutex conn_mutex_;
    std::weak_ptr<TcpConnection> last_conn_;
};

// ---- 原始 loopback 连接对（用于 BufferReader 游标实验，不经过 Reactor）----
class RawPair
{
public:
    SOCKET client = INVALID_SOCKET;
    SOCKET server = INVALID_SOCKET;

    RawPair()
    {
        sockaddr_in addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int n = static_cast<int>(sizeof(addr));
        SOCKET listener = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(listener != INVALID_SOCKET);
        CHECK(::bind(listener, reinterpret_cast<sockaddr*>(&addr), n) == 0);
        CHECK(::listen(listener, 1) == 0);
        CHECK(::getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &n) == 0);
        client = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(client != INVALID_SOCKET);
        CHECK(::connect(client, reinterpret_cast<sockaddr*>(&addr), n) == 0);
        server = ::accept(listener, nullptr, nullptr);
        ::closesocket(listener);
        CHECK(server != INVALID_SOCKET);
        int one = 1;
        ::setsockopt(client, IPPROTO_TCP, TCP_NODELAY,
                     reinterpret_cast<const char*>(&one), sizeof(one));
        ::setsockopt(server, IPPROTO_TCP, TCP_NODELAY,
                     reinterpret_cast<const char*>(&one), sizeof(one));
        // client 侧交给 BufferReader::Read，必须非阻塞
        u_long nonblock = 1;
        ::ioctlsocket(client, FIONBIO, &nonblock);
    }

    void WriteAll(const char* p, int n)
    {
        while (n > 0)
        {
            int w = ::send(server, p, n, 0);
            CHECK(w > 0);
            p += w;
            n -= w;
        }
    }

    void CloseServer()
    {
        if (server != INVALID_SOCKET) { ::closesocket(server); server = INVALID_SOCKET; }
    }
};

// 从测试客户端 socket 读取一个完整帧（4 字节头 + 正文）。
// 返回声明长度；0 表示 EOF；-1 表示超时。body_out 非空时把正文拷给它；
// 无论是否提供缓冲，正文都会从流中消费——只读头不读正文会让下一帧错位。
static int RecvFrame(SOCKET fd, int timeout_ms, char* body_out = nullptr, int body_cap = 0)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char head[4] = {0, 0, 0, 0};
    int got = 0;
    while (got < 4 && std::chrono::steady_clock::now() < deadline)
    {
        int r = ::recv(fd, head + got, 4 - got, 0);
        if (r > 0) { got += r; continue; }
        if (r == 0 && got == 0) return 0;           // 干净 EOF
        std::this_thread::sleep_for(std::chrono::milliseconds(2));  // RCVTIMEO 到期重试
    }
    if (got < 4) return -1;
    uint16_t len = ReadUint16BE(head);
    int body = static_cast<int>(len) - 4;
    if (body < 0 || body > 512) return -1;          // 防御：异常长度不读入
    char scratch[512];
    char* sink = (body_out && body <= body_cap) ? body_out : scratch;
    int bgot = 0;
    while (bgot < body && std::chrono::steady_clock::now() < deadline)
    {
        int r = ::recv(fd, sink + bgot, body - bgot, 0);
        if (r > 0) { bgot += r; continue; }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return bgot == body ? static_cast<int>(len) : -1;
}

int main()
{
    std::printf("[reactor_demo] start\n");

    // ========== 测试一~五：真实 Reactor（select 循环 + 定时器 + 任务队列）==========
    EventLoop loop(1);   // 客户端库：SelectTaskScheduler，1 个 IO 线程
    FramingServer server(&loop);

    // 选一个临时端口：先绑 0 拿系统分配值，Acceptor 带了 SO_REUSEADDR 可复用
    SOCKET probe = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int n = static_cast<int>(sizeof(addr));
    CHECK(::bind(probe, reinterpret_cast<sockaddr*>(&addr), n) == 0);
    CHECK(::getsockname(probe, reinterpret_cast<sockaddr*>(&addr), &n) == 0);
    uint16_t port = ntohs(addr.sin_port);
    ::closesocket(probe);

    CHECK(server.Start("127.0.0.1", port));
    std::printf("[reactor_demo] server listening on 127.0.0.1:%u\n", port);

    auto Connect = [&]() -> SOCKET {
        SOCKET s = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(s != INVALID_SOCKET);
        sockaddr_in a;
        std::memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
            std::fprintf(stderr, "FAIL loopback connect WSA=%d\n", WSAGetLastError());
            std::exit(2);
        }
        int one = 1;
        ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY,
                     reinterpret_cast<const char*>(&one), sizeof(one));
        // 收取用短超时，保证任何分支下的阻塞 recv 都有界
        DWORD rcv_ms = 200;
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO,
                     reinterpret_cast<const char*>(&rcv_ms), sizeof(rcv_ms));
        return s;
    };

    // ---- 测试一：半包等待（4 字节头完整、正文不足）----
    SOCKET c1 = Connect();
    char f1[9];
    PutHead(f1, 9, kCmdEcho);
    std::memcpy(f1 + 4, "HELLO", 5);
    ::send(c1, f1, 4, 0);                       // 只发包头
    CHECK(WaitFor([&] { return server.half_waits.load() == 1; }, 1000));
    CHECK(server.frames.load() == 0);           // 帧未完整，不得解析
    ::send(c1, f1 + 4, 5, 0);                   // 补齐正文
    CHECK(WaitFor([&] { return server.frames.load() == 1; }, 1000));
    char reply_body[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    CHECK(RecvFrame(c1, 1000, reply_body, 8) == 6);   // 收到 "OK" 回复帧
    CHECK(reply_body[0] == 'O' && reply_body[1] == 'K');
    std::printf("[reactor_demo] T1 half-packet wait OK (frames=%d half_waits=%d)\n",
                server.frames.load(), server.half_waits.load());

    // ---- 测试二：粘包（一次 send 两帧，一次回调内拆出两帧）----
    char f2[12];
    PutHead(f2, 6, kCmdEcho);
    f2[4] = 'A'; f2[5] = 'B';
    PutHead(f2 + 6, 6, kCmdEcho);
    f2[10] = 'C'; f2[11] = 'D';
    ::send(c1, f2, sizeof(f2), 0);
    CHECK(WaitFor([&] { return server.frames.load() == 3; }, 1000));
    // TCP 允许一次发送分多次读取，sticky_max 只是观测值。
    {
        int h1 = RecvFrame(c1, 1000);
        int h2 = RecvFrame(c1, 1000);
        std::printf("[reactor_demo] T2 reply frames: %d %d\n", h1, h2);
        CHECK(h1 == 6);
        CHECK(h2 == 6);
    }
    std::printf("[reactor_demo] T2 sticky frames OK (sticky_max=%d)\n", server.sticky_max.load());

    // ---- 测试三：非法长度断连（len=1 装不下包头）----
    char bad[4];
    PutHead(bad, 1, kCmdEcho);
    ::send(c1, bad, sizeof(bad), 0);
    CHECK(WaitFor([&] { return server.protocol_errors.load() == 1; }, 1000));
    int eof_ret = -2;
    char eof_probe = 0;
    CHECK(WaitFor([&] {                          // 服务端 Close 后客户端读到 EOF
        eof_ret = ::recv(c1, &eof_probe, 1, 0);
        return eof_ret == 0;
    }, 1000));
    ::closesocket(c1);
    std::printf("[reactor_demo] T3 invalid-length close OK\n");

    // ---- 测试四：服务端主动断开 ----
    SOCKET c2 = Connect();
    char f3[6];
    PutHead(f3, 6, kCmdEcho);
    f3[4] = 'X'; f3[5] = 'Y';
    ::send(c2, f3, sizeof(f3), 0);
    CHECK(WaitFor([&] { return server.frames.load() == 4; }, 1000));
    CHECK(RecvFrame(c2, 1000) == 6);  // 先读完回复，再验证 EOF
    TcpConnection::Ptr victim = server.TakeLastConn();
    if (!victim || victim->IsClosed()) {
        std::fprintf(stderr, "FAIL T4 missing live connection\n");
        return 1;
    }
    victim->DisConnect();                        // 主线程发起，库内加锁并摘除
    victim.reset();                              // 释放强引用，析构关 fd 发 FIN
    int svr_eof = -2;
    CHECK(WaitFor([&] {
        svr_eof = ::recv(c2, &eof_probe, 1, 0);
        return svr_eof == 0;
    }, 1000));
    ::closesocket(c2);
    std::printf("[reactor_demo] T4 server-initiated disconnect OK (recv=%d)\n", svr_eof);

    // T5 观察服务端句柄。逐条连接完成回声后才建立下一条，确保配对。
    auto echo = [&](SOCKET s) {
        CHECK(::send(s, f3, sizeof(f3), 0) == sizeof(f3));
        CHECK(RecvFrame(s, 1000) == 6);
    };
    SOCKET peers[3];
    int ids[3], largest = 0;
    for (int i = 0; i < 3; ++i) {
        peers[i] = Connect();
        echo(peers[i]);
        auto current = server.TakeLastConn();
        if (!current) return 1;
        ids[i] = current->GetSocket();
        if (ids[i] > ids[largest]) largest = i;
    }
    CHECK(ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2]);
    CHECK(::shutdown(peers[largest], SD_SEND) == 0);
    CHECK(WaitFor([&]{return ::recv(peers[largest], &eof_probe, 1, 0) == 0;}, 1000));
    ::closesocket(peers[largest]);
    for (int i = 0; i < 3; ++i) if (i != largest) echo(peers[i]);
    SOCKET fresh = Connect();
    echo(fresh);
    auto current = server.TakeLastConn();
    if (!current) return 1;
    std::printf("[reactor_demo] T5 removed=%d fresh=%d reused=%d\n",
                ids[largest], current->GetSocket(), current->GetSocket() == ids[largest]);
    current.reset();
    ::closesocket(fresh);
    for (int i = 0; i < 3; ++i) if (i != largest) ::closesocket(peers[i]);

    // ---- 测试六：定时器（重复、单次、移除后不再触发）----
    std::atomic<int> tick{0};
    TimerId repeat_id = loop.AddTimer([&tick] { ++tick; return true; }, 80);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(tick.load() >= 2 && tick.load() <= 6);
    loop.RemoveTimer(repeat_id);

    std::atomic<int> once{0};
    loop.AddTimer([&once] { ++once; return false; }, 50);
    CHECK(WaitFor([&] { return once.load() == 1; }, 500));
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    CHECK(once.load() == 1);                     // return false 后不重复

    std::atomic<int> removed{0};
    TimerId rid = loop.AddTimer([&removed] { ++removed; return true; }, 30);
    loop.RemoveTimer(rid);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(removed.load() == 0);
    std::printf("[reactor_demo] T6 timers OK (tick=%d)\n", tick.load());

    // ---- 测试七：跨线程 Post ----
    auto delay = std::make_shared<std::atomic<long long>>(-1);
    auto start = std::chrono::steady_clock::now();
    loop.GetTaskSchduler()->Post([delay, start] {
        delay->store(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count());
    });
    CHECK(WaitFor([&] { return delay->load() >= 0; }, 500));
    std::printf("[reactor_demo] T7 post delay_us=%lld\n", delay->load());

    server.Stop();

    // ========== 测试八：BufferReader 读写游标（真实 socket，不经 Reactor）==========
    {
        RawPair pair;
        std::string pattern(6000, '\0');
        for (int i = 0; i < 6000; ++i) pattern[i] = static_cast<char>(i % 251);
        pair.WriteAll(pattern.data(), 6000);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));

        BufferReader buf;
        std::printf("[reactor_demo] T8 buffer size before=%u\n", buf.Size());
        int reads = 0;
        bool complete = WaitFor([&] {
            int n = buf.Read(pair.client);
            if (n > 0) ++reads;
            CHECK(n == -1 || (n > 0 && n <= 4096));
            return buf.ReadableBytes() == 6000;
        }, 1000);
        if (!complete) return 1;
        CHECK(reads >= 2);
        std::printf("[reactor_demo] T8 calls=%d readable=%u size=%u\n",
                    reads, buf.ReadableBytes(), buf.Size());

        // 消费 5120 字节：读指针到达 vector 一半，触发 memmove 紧凑
        buf.Retrieve(5120);
        CHECK(buf.ReadableBytes() == 880);
        CHECK(std::memcmp(buf.Peek(), pattern.data() + 5120, 880) == 0);
        std::printf("[reactor_demo] T8 compaction OK readable=%u\n", buf.ReadableBytes());

        int r3 = buf.Read(pair.client);          // 服务端未关：无新数据 → -1
        CHECK(r3 == -1);
        pair.CloseServer();
        CHECK(WaitFor([&] { return buf.Read(pair.client) == 0; }, 1000));  // EOF → 0
        std::printf("[reactor_demo] T8 idle/EOF semantics OK\n");
    }

    std::printf("[reactor_demo] %s (failures=%d)\n",
                g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
