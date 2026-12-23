// sig_relay_demo.cpp — 第五章离线实验：信令拆包、同码重入、断线宽限与订阅恢复
//
// 被测对象是【真实的】服务端文件，未做任何修改：
//   ENET/SigServer/SigConnection.cpp      注册 / 分发 / 订阅 / 宽限 / 恢复 / 过期通知
//   ENET/SigServer/ConnectionManager.cpp  在线表 connMaps_ 与离线表 offlineMaps_
//   ENET/EdoyunNet/BufferReader.cpp       读写游标（Windows 分支）
// 只替换 TcpConnection 的 I/O，桩法与项目自带的 ENET/tests/handoff_flow_test.cpp 相同。
// 输入路径：真实 loopback socket → 真实 BufferReader::Read → 真实 SigConnection::OnRead。
// 输出路径：TcpConnection::Send 被替换为按连接排队，供断言读取。
//
// 不覆盖：epoll 事件分发、TcpConnection::Close → closeCb_ 的衔接、1 秒 / 100ms 巡检定时器、
// 机器人端 RobotSigClient。断开用 DisConnected() 直接调用，过期巡检用显式 now 调用同一组公开函数。
//
// 编译与运行命令见 05-信令拆包与重连.md 第 6 节。

#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef ERROR
#undef ERROR   // MinGW 的 winsock2.h 间接带入 wingdi.h 的宏 ERROR，与服务端 ResultCode::ERROR 同名。
#endif           // Linux 构建没有这个冲突；客户端头文件用 SERVER_ERROR 规避。

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// SigServer.h 只为桩函数 SigServer::GetRtmpBaseUrl 提供声明；不链接 SigServer.cpp
#include "../../ENET/SigServer/SigServer.h"
#include "../../ENET/SigServer/SigConnection.h"
#include "../../ENET/SigServer/ConnectionManager.h"

using Bytes = std::vector<char>;
static std::map<const TcpConnection*, std::vector<Bytes>> g_sent;

static int g_failures = 0;
#define CHECK(cond) do { \
    if (!(cond)) { std::printf("  FAIL line %d: %s\n", __LINE__, #cond); ++g_failures; } \
} while (0)

// ===================== TcpConnection 桩：只实现被测文件引用到的符号 =====================
TcpConnection::TcpConnection(TaskScheduler*, int) : is_closed_(false), task_schduler_(nullptr) {}
TcpConnection::~TcpConnection() = default;
void TcpConnection::HandleRead() {}
void TcpConnection::HandleWrite() {}
void TcpConnection::HandleClose() {}
void TcpConnection::HandleError() {}
void TcpConnection::Send(const char* data, uint32_t size)
{
    g_sent[this].emplace_back(data, data + size);
}
// SigServer.cpp 依赖 EdoyunNet 的 epoll 实现，本实验不链接它，只提供这一个取配置的函数
std::string SigServer::GetRtmpBaseUrl() { return "rtmp://127.0.0.1:1935/live"; }

// ===================== Peer：一条"已 accept 的信令连接" =====================
class Peer : public SigConnection
{
public:
    explicit Peer(const char* name) : SigConnection(nullptr, -1, false), name_(name)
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
        read_ = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(read_ != INVALID_SOCKET);
        CHECK(::connect(read_, reinterpret_cast<sockaddr*>(&addr), n) == 0);
        write_ = ::accept(listener, nullptr, nullptr);
        ::closesocket(listener);
        CHECK(write_ != INVALID_SOCKET);
        int one = 1;
        ::setsockopt(write_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
        // read_ 端模拟服务端持有的非阻塞 fd，交给真实 BufferReader::Read
        u_long nonblock = 1;
        ::ioctlsocket(read_, FIONBIO, &nonblock);
    }

    ~Peer() override
    {
        g_sent.erase(this);
        if (read_ != INVALID_SOCKET) ::closesocket(read_);
        if (write_ != INVALID_SOCKET) ::closesocket(write_);
    }

    // 把 n 字节按 chunks 的分段写入 socket。每写一段，就把这一段全部读进真实
    // BufferReader，并在每次 Read 之后调用真实 OnRead——与"一次可读事件一次 HandleRead"一致。
    // 返回 false 表示真实 OnRead 判定协议错误；随后按 TcpConnection::HandleRead 的做法
    // 调用 DisConnected()（真实代码经 Close → closeCb_ 到达同一函数）。
    bool Feed(const void* data, size_t n, std::vector<size_t> chunks = std::vector<size_t>())
    {
        if (chunks.empty()) chunks.push_back(static_cast<size_t>(-1));
        const char* p = static_cast<const char*>(data);
        size_t off = 0, ci = 0;
        while (off < n)
        {
            size_t k = std::min(n - off, chunks[ci++ % chunks.size()]);
            WriteAll(p + off, k);
            size_t got = 0;
            while (got < k)
            {
                int r = reader_.Read(static_cast<int>(read_));
                if (r > 0)
                {
                    got += static_cast<size_t>(r);
                    if (!OnRead(reader_))
                    {
                        DisConnected();
                        return false;
                    }
                }
                else if (r == 0)
                {
                    CHECK(r != 0 && "unexpected EOF");
                    return false;
                }
                else
                {
                    std::this_thread::yield();
                }
            }
            off += k;
        }
        return true;
    }

    template <class T>
    bool Deliver(const T& msg, std::vector<size_t> chunks = std::vector<size_t>())
    {
        return Feed(&msg, sizeof(T), chunks);
    }

    // 取最早一条回复，校验长度与命令字
    template <class T>
    T Expect(uint16_t cmd)
    {
        auto& q = g_sent[this];
        T out;
        CHECK(!q.empty());
        if (q.empty()) return out;
        CHECK(q.front().size() == sizeof(out));
        std::memcpy(static_cast<void*>(&out), q.front().data(), std::min(q.front().size(), sizeof(out)));
        q.erase(q.begin());
        CHECK(out.cmd == cmd);
        return out;
    }

    Bytes TakeRaw()
    {
        auto& q = g_sent[this];
        CHECK(!q.empty());
        if (q.empty()) return Bytes();
        Bytes out = q.front();
        q.erase(q.begin());
        return out;
    }

    size_t Pending() const
    {
        auto it = g_sent.find(this);
        return it == g_sent.end() ? 0 : it->second.size();
    }

    ResultCode Join(const std::string& code)
    {
        Join_body j;
        j.SetId(code);
        Deliver(j);
        return Expect<JoinReply_body>(JOIN).result;
    }

    uint32_t Readable() const { return reader_.ReadableBytes(); }
    const char* Name() const { return name_; }

private:
    void WriteAll(const char* p, size_t n)
    {
        while (n > 0)
        {
            int w = ::send(write_, p, static_cast<int>(n), 0);
            CHECK(w > 0);
            if (w <= 0) return;
            p += w;
            n -= static_cast<size_t>(w);
        }
    }

    const char* name_;
    SOCKET read_ = INVALID_SOCKET;     // 服务端视角的连接 fd
    SOCKET write_ = INVALID_SOCKET;    // 对端视角，测试往这里写
    BufferReader reader_;
};

// ===================== 场景辅助 =====================
static ConnectionManager* Manager() { return ConnectionManager::GetInstance(); }

// 把所有未到期记录按"已过期"取出并通知，用于场景之间的隔离
static void SweepAll()
{
    auto expired = Manager()->TakeExpired(NowMillis() + 3600 * 1000);
    for (auto& item : expired)
    {
        SigConnection::NotifyOffline(item.first, item.second.peers);
    }
}

// 建立 puller → dev 的订阅：OBTAINSTREAM、CREATESTREAM、回执、PLAYSTREAM
static std::string Subscribe(Peer& dev, Peer& puller, const std::string& devCode)
{
    ObtainStream_body req;
    req.SetId(devCode);
    puller.Deliver(req);
    auto create = dev.Expect<CreateStream_body>(CREATESTREAM);
    CHECK(create.GetstreamAddres() == std::string("rtmp://127.0.0.1:1935/live/") + devCode);
    CHECK(puller.Expect<ObtainStreamReply_body>(OBTAINSTREAM).result == SUCCESSFUL);

    CreateStreamReply_body started;
    started.SetCode(SUCCESSFUL);
    started.SetstreamAddres(create.GetstreamAddres());
    dev.Deliver(started);
    auto play = puller.Expect<PlayStream_body>(PLAYSTREAM);
    CHECK(play.result == SUCCESSFUL && play.GetstreamAddres() == create.GetstreamAddres());
    CHECK(dev.GetRoleState() == PUSHER && puller.GetRoleState() == PULLER);
    return play.GetstreamAddres();
}

static bool HasCustom(const Peer& p, const std::string& code)
{
    const auto list = p.GetCustoms();
    return std::find(list.begin(), list.end(), code) != list.end();
}

int main()
{
    WSADATA wsa;
    CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    std::printf("[sig_relay] start\n");

    // ---------- T1 手拆两包：JOIN(14) + HEARTBEAT(12) 在每个字节边界切开 ----------
    {
        Join_body j;
        j.SetId("t1dev");
        Heartbeat_body h;
        h.timestamp = 0x1122334455667788ull;
        unsigned char buf[26];
        std::memcpy(buf, &j, sizeof(j));
        std::memcpy(buf + sizeof(j), &h, sizeof(h));
        CHECK(sizeof(j) == 14 && sizeof(h) == 12);

        int ok_points = 0;
        for (size_t k = 1; k < sizeof(buf); ++k)
        {
            auto p = std::make_shared<Peer>("t1");
            CHECK(p->Feed(buf, sizeof(buf), {k, sizeof(buf) - k}));
            CHECK(p->Pending() == 2);                       // 恰好两条回复，不多不少
            CHECK(p->Expect<JoinReply_body>(JOIN).result == SUCCESSFUL);
            CHECK(p->Expect<HeartbeatReply_body>(HEARTBEAT).timestamp == h.timestamp);   // 时间戳原样回显
            CHECK(p->Readable() == 0);                      // 26 字节全部消费
            p->DisConnected();
            ++ok_points;
        }
        // 逐字节到达：26 次可读事件，前 3 次连长度都读不到
        {
            auto p = std::make_shared<Peer>("t1b");
            std::vector<size_t> ones(sizeof(buf), 1);
            CHECK(p->Feed(buf, sizeof(buf), ones));
            CHECK(p->Pending() == 2 && p->Readable() == 0);
            p->DisConnected();
        }
        std::printf("[sig_relay] T1 split points OK=%d/25, byte-by-byte OK\n", ok_points);
        SweepAll();
    }

    // ---------- T3 同码重入：同一连接、两条在线连接、清理后重新注册 ----------
    {
        auto p1 = std::make_shared<Peer>("p1");
        CHECK(p1->Join("robot08") == SUCCESSFUL);
        CHECK(Manager()->Size() == 1);

        {
            Join_body again;
            again.SetId("robot08");
            p1->Deliver(again);
            CHECK(p1->Expect<JoinReply_body>(JOIN).result == ERROR);     // 同一连接重复 JOIN
            CHECK(p1->GetRoleState() == IDLE);
        }

        auto p2 = std::make_shared<Peer>("p2");
        CHECK(p2->Join("robot08") == ERROR);                             // 另一条连接同码：在线表已有
        CHECK(p2->GetRoleState() == NONE && p2->GetCode().empty());
        CHECK(Manager()->Size() == 1);
        p2->DisConnected();                                               // 被拒连接关闭
        p2.reset();
        CHECK(Manager()->TakeExpired(NowMillis() + 60000).empty());       // 没有留下离线记录

        p1->DisConnected();                                               // 空闲连接（无关系）
        CHECK(Manager()->Size() == 0);
        CHECK(Manager()->TakeExpired(NowMillis() + 60000).empty());       // 不进入宽限期

        auto p3 = std::make_shared<Peer>("p3");
        CHECK(p3->Join("robot08") == SUCCESSFUL);                         // 全新注册
        CHECK(p3->GetRoleState() == IDLE && p3->GetCustoms().empty());
        p3->DisConnected();
        std::printf("[sig_relay] T3 same-code re-entry OK\n");
    }

    // ---------- T12 心跳判定边界与"任意上行都算活动" ----------
    {
        auto p = std::make_shared<Peer>("hb");
        CHECK(p->Join("robot05") == SUCCESSFUL);
        const int64_t t0 = p->LastActiveTime();
        CHECK(!p->IsHeartbeatTimeout(t0 + 15000, 15000));     // 恰好 15000 不算超时
        CHECK(p->IsHeartbeatTimeout(t0 + 15001, 15000));      // 严格大于才超时
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const unsigned char half[2] = {0x0C, 0x00};
        CHECK(p->Feed(half, sizeof(half)));
        CHECK(p->LastActiveTime() > t0);                     // 半包也刷新活动时间
        CHECK(p->Readable() == 2);                           // 头不完整：不读长度、不消费
        p->DisConnected();
        std::printf("[sig_relay] T12 heartbeat boundary OK\n");
    }

    // ---------- T13 长度校验宽严不一（真实 handler 行为）----------
    {
        {
            Join_body j;
            j.SetId("robot07");
            j.len = 20;                                      // 比 sizeof(Join_body) 多 6 字节
            std::vector<char> raw(20, 0);
            std::memcpy(raw.data(), &j, sizeof(j));
            auto x = std::make_shared<Peer>("x");
            CHECK(x->Feed(raw.data(), raw.size()));
            CHECK(x->Expect<JoinReply_body>(JOIN).result == SUCCESSFUL);   // 用 >=：接受
            x->DisConnected();
        }
        {
            Join_body j;
            j.SetId("robot07");
            j.len = 13;                                      // 少 1 字节
            std::vector<char> raw(13, 0);
            std::memcpy(raw.data(), &j, raw.size());
            auto x = std::make_shared<Peer>("x-short");
            CHECK(x->Feed(raw.data(), raw.size()));
            CHECK(x->Expect<JoinReply_body>(JOIN).result == ERROR);        // 用 >=：拒绝并回 ERROR
            CHECK(x->GetRoleState() == NONE && Manager()->Size() == 0);     // 未登记
            x->DisConnected();
        }
        auto d = std::make_shared<Peer>("d5");
        CHECK(d->Join("robot06") == SUCCESSFUL);
        auto c = std::make_shared<Peer>("c6");
        CHECK(c->Join("C6") == SUCCESSFUL);
        Subscribe(*d, *c, "robot06");

        {
            Heartbeat_body h;
            h.timestamp = 123;
            h.len = 13;                                      // 多 1 字节
            std::vector<char> raw(13, 0);
            std::memcpy(raw.data(), &h, sizeof(h));
            CHECK(c->Feed(raw.data(), raw.size()));
            CHECK(c->Expect<HeartbeatReply_body>(HEARTBEAT).timestamp == 123);   // 用 >=：仍回复

            Heartbeat_body hs;
            hs.timestamp = 456;
            hs.len = 11;                                     // 少 1 字节
            std::vector<char> raws(11, 0);
            std::memcpy(raws.data(), &hs, raws.size());
            CHECK(c->Feed(raws.data(), raws.size()));
            CHECK(c->Pending() == 0);                        // 不回复
        }
        {
            RobotState_body s;
            s.linear = 0.5f;
            s.len = 39;                                      // 少 1 字节
            std::vector<char> raw(39, 0);
            std::memcpy(raw.data(), &s, raw.size());
            CHECK(d->Feed(raw.data(), raw.size()));
            CHECK(c->Pending() == 0);                        // 用 ==：整包被忽略
        }
        {
            Estop_body t;                                    // 触发：少 1 字节
            t.len = 5;
            std::vector<char> raw(5, 0);
            std::memcpy(raw.data(), &t, raw.size());
            CHECK(c->Feed(raw.data(), raw.size()));
            CHECK(d->Pending() == 0);                        // 用 >=：不转发
        }
        {
            Estop_body e;
            e.state = ESTOP_RELEASED;
            e.len = 7;                                       // 解除：多 1 字节
            std::vector<char> raw(7, 0);
            std::memcpy(raw.data(), &e, sizeof(e));
            CHECK(c->Feed(raw.data(), raw.size()));
            CHECK(d->Pending() == 0);                        // 用 ==：被忽略

            Estop_body t;                                    // 触发：多 1 字节
            t.len = 7;
            std::memcpy(raw.data(), &t, sizeof(t));
            CHECK(c->Feed(raw.data(), raw.size()));
            const Bytes fwd = d->TakeRaw();                  // 头 4 字节、reason@4、state@5，第 7 字节是多余的
            CHECK(fwd.size() == 7 && static_cast<unsigned char>(fwd[2]) == ESTOP);
            CHECK(static_cast<unsigned char>(fwd[4]) == ESTOP_OPERATOR);
            CHECK(static_cast<unsigned char>(fwd[5]) == ESTOP_TRIGGERED);     // 用 >=：连同多余字节一起转发
        }
        c->DisConnected();
        d->DisConnected();
        SweepAll();
        std::printf("[sig_relay] T13 length checks OK\n");
    }

    // ---------- T5 控制端断线 → 宽限 → 同码重入：恢复订阅与角色，不恢复控制权 ----------
    std::shared_ptr<Peer> dev, puller2;
    std::string url;
    {
        dev = std::make_shared<Peer>("dev");
        CHECK(dev->Join("robot01") == SUCCESSFUL);
        auto puller = std::make_shared<Peer>("puller");
        CHECK(puller->Join("C1") == SUCCESSFUL);
        url = Subscribe(*dev, *puller, "robot01");

        Velocity_body v1;
        v1.seq = 1;
        v1.linear = 0.3f;
        puller->Deliver(v1);
        CHECK(dev->Expect<Velocity_body>(VELOCITY).seq == 1);
        CHECK(dev->IsController("C1"));

        puller->DisConnected();                              // 控制端失联（有订阅关系）
        const auto estop = dev->Expect<Estop_body>(ESTOP);   // 立刻注入失联急停，不等 30 秒
        CHECK(estop.state == ESTOP_TRIGGERED && estop.reason == ESTOP_CTRL_LOST);
        CHECK(dev->Pending() == 0);                          // 没有补发别的通知
        CHECK(!dev->IsController("C1"));                     // 控制权已释放
        CHECK(Manager()->Size() == 1);                       // 死连接已移出在线表
        CHECK(dev->GetRoleState() == PUSHER && dev->GetCustoms().size() == 1);   // 设备侧关系暂留
        CHECK(Manager()->TakeExpired(NowMillis()).empty());  // 未到 30 秒：不取出
        puller.reset();

        puller2 = std::make_shared<Peer>("puller2");
        CHECK(puller2->Join("C1") == SUCCESSFUL);
        CHECK(puller2->GetRoleState() == PULLER);            // 全新注册应为 IDLE，这里恢复为 PULLER
        CHECK(puller2->GetCustoms().size() == 1 && puller2->GetCustoms()[0] == "robot01");
        CHECK(dev->GetCustoms().size() == 1 && HasCustom(*dev, "C1"));   // 双向补回且去重
        CHECK(!dev->IsController("C1"));                     // 控制权不随会话恢复

        RobotState_body st;
        st.linear = 0.25f;
        dev->Deliver(st);                                    // 设备遥测经重指的 conn_ 到达新连接
        const auto got = puller2->Expect<RobotState_body>(ROBOTSTATE);
        CHECK(got.linear == 0.25f && got.is_controller == 0);

        Velocity_body v2;
        v2.seq = 7;
        v2.linear = 0.1f;
        puller2->Deliver(v2);                                // 默认模式：一条运动指令即可重新取得控制权
        CHECK(dev->Expect<Velocity_body>(VELOCITY).seq == 7);
        CHECK(dev->IsController("C1"));
        std::printf("[sig_relay] T5 puller rejoin OK\n");
    }

    // ---------- T6 设备断线 → 宽限 → 同码重入：恢复 PUSHER 与流地址，不重启推流 ----------
    {
        CHECK(Manager()->Size() == 2);
        dev->DisConnected();                                 // 设备失联（有订阅关系）
        CHECK(puller2->Pending() == 0);                      // 控制端没有收到任何通知
        CHECK(puller2->GetRoleState() == PULLER);            // 控制端自己仍认为在控制
        CHECK(Manager()->Size() == 1);
        dev.reset();                                         // 旧连接对象销毁，控制端持有的 weak_ptr 失效

        Velocity_body v3;
        v3.seq = 8;
        v3.linear = 0.2f;
        CHECK(puller2->Deliver(v3));                         // 指令到达服务端后无处转发
        CHECK(puller2->Pending() == 0);

        auto probe = std::make_shared<Peer>("probe");
        CHECK(probe->Join("probe") == SUCCESSFUL);
        DeviceList_body listReq;
        probe->Deliver(listReq);
        const auto list = probe->Expect<DeviceList_body>(LIST_DEVICES);
        CHECK(list.count == 0 && list.GetDevices().empty()); // 设备立刻从在线列表消失，不等 30 秒

        auto dev2 = std::make_shared<Peer>("dev2");
        CHECK(dev2->Join("robot01") == SUCCESSFUL);
        CHECK(dev2->GetRoleState() == PUSHER);               // 恢复为推流端
        CHECK(dev2->GetStreamAddres() == url);               // 流地址随记录恢复
        CHECK(dev2->GetCustoms().size() == 1 && HasCustom(*dev2, "C1"));
        CHECK(dev2->Pending() == 0);                         // 恢复过程不补发 CREATESTREAM
        CHECK(!dev2->IsController("C1"));

        RobotState_body st;
        st.angular = -0.5f;
        dev2->Deliver(st);                                   // 遥测重新到达仍在线的控制端
        CHECK(puller2->Expect<RobotState_body>(ROBOTSTATE).angular == -0.5f);

        auto viewer = std::make_shared<Peer>("viewer");
        CHECK(viewer->Join("V1") == SUCCESSFUL);
        ObtainStream_body req;
        req.SetId("robot01");
        viewer->Deliver(req);
        const auto play = viewer->Expect<PlayStream_body>(PLAYSTREAM);
        CHECK(play.result == SUCCESSFUL && play.GetstreamAddres() == url);   // 新观看者直接拿到地址
        CHECK(dev2->Pending() == 0);                         // 走 PUSHER 分支：不要求设备重新推流

        viewer->DisConnected();
        probe->DisConnected();
        dev2->DisConnected();
        SweepAll();                                          // 隔离后续场景：控制端随之回到 IDLE
        std::printf("[sig_relay] T6 device rejoin OK\n");
    }

    // ---------- T7 宽限到期：通知对端并回 IDLE；到期后同码重入等于全新注册 ----------
    {
        auto d = std::make_shared<Peer>("d");
        CHECK(d->Join("robot02") == SUCCESSFUL);
        auto v1 = std::make_shared<Peer>("v1");
        CHECK(v1->Join("C3") == SUCCESSFUL);
        auto v2 = std::make_shared<Peer>("v2");
        CHECK(v2->Join("C4") == SUCCESSFUL);
        Subscribe(*d, *v1, "robot02");
        ObtainStream_body req;
        req.SetId("robot02");
        v2->Deliver(req);
        CHECK(v2->Expect<PlayStream_body>(PLAYSTREAM).result == SUCCESSFUL);
        CHECK(d->GetCustoms().size() == 2);

        v1->DisConnected();
        CHECK(d->GetCustoms().size() == 2);                  // 宽限期内关系保留
        CHECK(Manager()->TakeExpired(NowMillis()).empty());

        auto expired = Manager()->TakeExpired(NowMillis() + 31000);   // 30 秒后的巡检
        CHECK(expired.size() == 1 && expired[0].first == "C3" && expired[0].second.role == PULLER);
        SigConnection::NotifyOffline(expired[0].first, expired[0].second.peers);
        CHECK(d->Expect<DeleteStream_body>(DELETESTREAM).streamCount == 1);   // 还剩一个观看者
        CHECK(d->GetRoleState() == PUSHER && d->GetCustoms().size() == 1 && HasCustom(*d, "C4"));
        v1.reset();

        v2->DisConnected();
        auto expired2 = Manager()->TakeExpired(NowMillis() + 31000);
        CHECK(expired2.size() == 1 && expired2[0].first == "C4");
        SigConnection::NotifyOffline(expired2[0].first, expired2[0].second.peers);
        CHECK(d->Expect<DeleteStream_body>(DELETESTREAM).streamCount == 0);   // 无人观看
        CHECK(d->GetRoleState() == IDLE && d->GetCustoms().empty());          // 设备回到空闲
        CHECK(Manager()->TakeExpired(NowMillis() + 31000).empty());           // 记录已被取走
        v2.reset();

        auto v1b = std::make_shared<Peer>("v1b");
        CHECK(v1b->Join("C3") == SUCCESSFUL);
        CHECK(v1b->GetRoleState() == IDLE && v1b->GetCustoms().empty());      // 过期后：全新会话
        v1b->DisConnected();
        d->DisConnected();
        std::printf("[sig_relay] T7 grace expiry OK\n");
    }

    // ---------- T8 双方先后掉线、设备先回来：半恢复，控制端的 OBTAINSTREAM 可修复 ----------
    {
        auto d3 = std::make_shared<Peer>("d3");
        CHECK(d3->Join("robot03") == SUCCESSFUL);
        auto c5 = std::make_shared<Peer>("c5");
        CHECK(c5->Join("C5") == SUCCESSFUL);
        const std::string url3 = Subscribe(*d3, *c5, "robot03");

        c5->DisConnected();                                  // 控制端先掉
        CHECK(d3->Pending() == 0);                           // 它从未发过运动指令、未持有控制权：
                                                           // NotifyControllerLost 不注入失联急停（对照 T5）
        c5.reset();
        d3->DisConnected();                                  // 设备也掉
        d3.reset();

        auto d4 = std::make_shared<Peer>("d4");
        CHECK(d4->Join("robot03") == SUCCESSFUL);
        CHECK(d4->GetRoleState() == IDLE);                   // 对端不在线：没有可恢复的关系
        CHECK(d4->GetStreamAddres() == url3);                // 但流地址已随记录写回
        CHECK(d4->GetCustoms().empty());

        auto c5b = std::make_shared<Peer>("c5b");
        CHECK(c5b->Join("C5") == SUCCESSFUL);
        CHECK(c5b->GetRoleState() == PULLER && c5b->GetCustoms().size() == 1);
        CHECK(d4->GetCustoms().size() == 1 && HasCustom(*d4, "C5"));   // 设备侧记下了订阅者
        CHECK(d4->GetRoleState() == IDLE);                   // 角色却没有回到 PUSHER：半恢复

        RobotState_body st;
        st.linear = 0.5f;
        d4->Deliver(st);
        CHECK(c5b->Pending() == 0);                          // 遥测被 HandleRobotState 的 PUSHER 检查挡下

        Velocity_body v;
        v.seq = 3;
        c5b->Deliver(v);
        CHECK(d4->Expect<Velocity_body>(VELOCITY).seq == 3);   // 指令仍会被转发

        ObtainStream_body req;                               // Windows 客户端 JOIN 成功后固定补发这一条
        req.SetId("robot03");
        c5b->Deliver(req);
        CHECK(c5b->Expect<ObtainStreamReply_body>(OBTAINSTREAM).result == SUCCESSFUL);   // 同目标不判"忙碌"
        CHECK(d4->Expect<CreateStream_body>(CREATESTREAM).GetstreamAddres() ==
              std::string("rtmp://127.0.0.1:1935/live/robot03"));                          // 走 IDLE 分支要求推流
        CreateStreamReply_body ok;
        ok.SetCode(SUCCESSFUL);
        ok.SetstreamAddres(url3);
        d4->Deliver(ok);
        CHECK(c5b->Expect<PlayStream_body>(PLAYSTREAM).result == SUCCESSFUL);
        CHECK(d4->GetRoleState() == PUSHER);                 // 修复完成

        RobotState_body st2;
        st2.linear = 0.4f;
        d4->Deliver(st2);
        CHECK(c5b->Expect<RobotState_body>(ROBOTSTATE).linear == 0.4f);
        c5b->DisConnected();
        d4->DisConnected();
        SweepAll();
        std::printf("[sig_relay] T8 half-restore then heal OK\n");
    }

    // ---------- T10 长度被改坏：要么断连，要么永远等不齐——没有重同步手段 ----------
    {
        Join_body j;
        j.SetId("robot09");
        {
            Heartbeat_body h;
            h.timestamp = 0;                                 // 残余 8 字节全 0 → 读出 len=0
            unsigned char buf[26];
            std::memcpy(buf, &j, sizeof(j));
            std::memcpy(buf + sizeof(j), &h, sizeof(h));
            buf[0] = 18;                                     // 篡改：14 → 18
            auto p = std::make_shared<Peer>("desync-a");
            CHECK(p->Feed(buf, sizeof(buf)) == false);       // 真实 OnRead 判协议错误
            CHECK(p->GetRoleState() == CLOSE);
        }
        {
            Heartbeat_body h;
            h.timestamp = 0x200;                             // 残余头两字节 00 02 → len=512
            unsigned char buf[26];
            std::memcpy(buf, &j, sizeof(j));
            std::memcpy(buf + sizeof(j), &h, sizeof(h));
            buf[0] = 18;
            auto p = std::make_shared<Peer>("desync-b");
            CHECK(p->Feed(buf, sizeof(buf)) == true);        // 没有任何报错
            CHECK(p->Expect<JoinReply_body>(JOIN).result == SUCCESSFUL);   // 第一帧照常接受
            CHECK(p->Pending() == 0);                        // 心跳回复永远不会来
            CHECK(p->Readable() == 8);                       // 8 字节滞留，等待凑满 512
            p->DisConnected();
        }
        std::printf("[sig_relay] T10 desync OK\n");
    }

    // ---------- T11 设备码读取依赖 NUL 结尾 ----------
    {
        struct Box
        {
            Join_body j;
            char tail[8];
        };
        Box box;
        box.j = Join_body();
        std::memset(box.j.id.data(), 'A', 10);               // 10 字节不留 NUL
        std::memset(box.tail, 'B', 7);
        box.tail[7] = '\0';
        const std::string got = box.j.GetId();               // 受控布局：证明 GetId 会越过数组
        std::printf("[sig_relay] T11a GetId length=%zu (array holds 10)\n", got.size());
        CHECK(got.size() == 17);

        auto p = std::make_shared<Peer>("overread");
        Velocity_body v;                                     // 偏移 14、15 落下 'B' 'B'
        v.timestamp = 0x4242000000000000ull;
        p->Deliver(v);                                       // 未注册连接：被忽略，字节留在接收缓冲区
        Join_body j;
        std::memset(j.id.data(), 'A', 10);
        p->Deliver(j);                                       // 经真实解析路径
        CHECK(p->Expect<JoinReply_body>(JOIN).result == SUCCESSFUL);
        const std::string code = p->GetCode();
        std::printf("[sig_relay] T11b registered code length=%zu\n", code.size());
        CHECK(code.size() == 12);                            // 10 个 'A' + 缓冲区残留的 2 字节
        CHECK(code.compare(0, 10, std::string(10, 'A')) == 0);
        p->DisConnected();
    }

    // ---------- 收尾 ----------
    puller2->DisConnected();
    puller2.reset();
    SweepAll();
    CHECK(Manager()->Size() == 0);
    CHECK(g_sent.empty());

    std::printf("[sig_relay] %s (failures=%d)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
    WSACleanup();
    return g_failures == 0 ? 0 : 1;
}
