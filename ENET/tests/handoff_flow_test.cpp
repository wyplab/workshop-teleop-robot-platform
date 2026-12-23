// Real SigConnection dispatch and ConnectionManager, replacing only I/O and
// the stream address. Optional synchronous loopback, no device or media.
#include "ENET/SigServer/SigConnection.h"
#include "ENET/SigServer/SigServer.h"
#include "ENET/RobotSim/SimStopResponder.h"
#include <cstdlib>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x "\n"; std::exit(1); } } while (0)
using Bytes = std::vector<char>;
static std::map<const TcpConnection*, std::vector<Bytes>> sent;

#ifdef TELEOP_TEST_TCP
#include "loopback.h"
#endif

TcpConnection::TcpConnection(TaskScheduler*, int) : is_closed_(false), task_schduler_(nullptr) {}
TcpConnection::~TcpConnection() = default;
void TcpConnection::HandleRead() {}
void TcpConnection::HandleWrite() {}
void TcpConnection::HandleClose() {}
void TcpConnection::HandleError() {}
void TcpConnection::Send(const char* data, uint32_t size) {
#ifdef TELEOP_TEST_TCP
    sent[this].push_back(links.at(this)->reply(data, size));
#else
    sent[this].emplace_back(data, data + size);
#endif
}
#ifndef TELEOP_TEST_TCP
BufferReader::~BufferReader() = default;
void BufferReader::Retrieve(size_t) { std::abort(); } // frame parser is not part of this test
#endif
std::string SigServer::GetRtmpBaseUrl() { return "rtmp://localhost/live"; }

class Peer : public SigConnection {
public:
#ifdef TELEOP_TEST_TCP
    Loopback link;
    BufferReader reader;
    explicit Peer(bool mode) : SigConnection(nullptr, -1, mode) {
        links[this] = &link;
        sent[this].clear();
    }
    ~Peer() { links.erase(this); }
    void deliver(const packet_head& msg) {
        const char* p = reinterpret_cast<const char*>(&msg);
        CHECK(msg.len > 2);
        for (int size : {2, int(msg.len) - 2}) {
            Loopback::writeAll(link.client, p, size);
            p += size;
            while (size > 0) {
                int n = reader.Read(static_cast<int>(link.server));
                CHECK(n > 0 && n <= size);
                size -= n;
                CHECK(OnRead(reader));
            }
            CHECK(reader.ReadableBytes() == (p == reinterpret_cast<const char*>(&msg) + 2 ? 2u : 0u));
        }
    }
#else
    explicit Peer(bool mode) : SigConnection(nullptr, -1, mode) {}
    void deliver(const packet_head& msg) { DispatchPacket(&msg); }
#endif
    void join(const std::string& id) {
        Join_body j; j.SetId(id); deliver(j);
        CHECK(GetCode() == id);
    }
    void watch() {
        ObtainStream_body req; req.SetId("sim"); deliver(req);
        CHECK(GetRoleState() == PULLER);
    }
    SimStopFrame frame(uint8_t phase) {
        SimStopFrame f;
        const auto& list = sent[this];
        CHECK(!list.empty() && list.back().size() == sizeof(f));
        std::memcpy(static_cast<void*>(&f), list.back().data(), sizeof(f));
        CHECK(f.valid() && f.phase == phase);
        return f;
    }
};

int main(int argc, char**) {
    const bool guarded = argc == 1;
    auto device = std::make_shared<Peer>(guarded);
    auto a = std::make_shared<Peer>(guarded);
    auto b = std::make_shared<Peer>(guarded);
    device->join("sim");
    a->join("seatA"); b->join("seatB");
    a->watch();
    CreateStreamReply_body started;
    started.SetCode(SUCCESSFUL); started.SetstreamAddres("rtmp://localhost/live/sim");
    device->deliver(started);
    CHECK(device->GetRoleState() == PUSHER);
    b->watch();
    Velocity_body tick; tick.seq = 1;
    a->deliver(tick);
    if (!guarded) {
        CHECK(device->IsController("seatA"));
        b->deliver(tick);
        CHECK(!device->IsController("seatB"));
    } else {
        CHECK(!device->IsController("seatA"));
        Estop_body claim;
        claim.state = ESTOP_RELEASED;
        RecordCtrl_body record;
        b->deliver(record);
        CHECK(!device->IsController("seatB"));
        TeleopSafety safety;
        SimRobot model;
        SimStopResponder responder;
        SimStopFrame ack, sample, scratch;
        auto confirm = [&] {
            auto req = device->frame(SimStopFrame::Request);
            CHECK(responder.receive(req, safety, model, true, ack));
            device->deliver(ack);
            a->deliver(claim);
            CHECK(!device->IsController("seatA")); // ACK alone
            device->PollStopProof(NowMillis());
            const auto probe = device->frame(SimStopFrame::Probe);
            CHECK(!responder.receive(probe, safety, model, true, scratch));
            CHECK(!responder.afterStep(model, safety, sample));
            const auto out = safety.GetOutput();
            model.Step(.02f, out.linear, out.angular, out.pan_rate, out.tilt_rate, out.estop, out.reason);
            CHECK(responder.afterStep(model, safety, sample));
            device->deliver(sample);
        };
        confirm();
        RobotState_body moving;
        moving.estop = ESTOP_TRIGGERED;
        moving.linear = .25f;
        device->deliver(moving);
        b->deliver(claim);
        CHECK(!device->IsController("seatB")); // a later contradictory observation revokes proof
        confirm();
        a->deliver(tick); b->deliver(record);
        CHECK(!device->IsController("seatA") && !device->IsController("seatB"));
        a->deliver(claim); b->deliver(claim);
        CHECK(device->IsController("seatA") && !device->IsController("seatB"));
        safety.OnEstop(ESTOP_RELEASED, ESTOP_OPERATOR, NowMillis());
        const auto before = sent[device.get()].size();
        b->deliver(tick);
        CHECK(sent[device.get()].size() == before);
        a->deliver(tick); a->deliver(tick);
        CHECK(sent[device.get()].size() == before + 1);
        model.Step(.02f, .2f, 0, 0, 0, false, ESTOP_NONE);
        CHECK(model.GetSnapshot().linear > 0);
        a->DisConnected();
        CHECK(!device->IsController("seatA"));
        // Delayed replies cannot release the new fence.
        device->deliver(ack); device->deliver(sample);
        b->deliver(claim);
        CHECK(!device->IsController("seatB"));
        a = std::make_shared<Peer>(true);
        a->join("seatA");
        CHECK(a->GetRoleState() == PULLER && !device->IsController("seatA"));
        confirm();
        b->deliver(claim);
        CHECK(device->IsController("seatB"));
        Velocity_body priorVel; priorVel.seq = 21;
        Gimbal_body priorGimbal; priorGimbal.seq = 22;
        const auto startCount = sent[device.get()].size();
        b->deliver(priorVel); b->deliver(priorGimbal);
        CHECK(sent[device.get()].size() == startCount + 2);
        a->deliver(Estop_body()); // observer can still stop
        CHECK(!device->IsController("seatB"));
        b->deliver(claim);
        CHECK(!device->IsController("seatB"));
        confirm();
        b->deliver(claim);
        CHECK(device->IsController("seatB"));
        // Same seat, same TCP connection, new grant: replay must not cross it.
        const auto afterGrant = sent[device.get()].size();
        b->deliver(priorVel); b->deliver(priorGimbal);
        std::cout << "REPLAY forwarded=" << (sent[device.get()].size()-afterGrant) << " expected=0" << std::endl;
        CHECK(sent[device.get()].size() == afterGrant);
        priorVel.seq = 23; priorGimbal.seq = 24;
        b->deliver(priorVel); b->deliver(priorGimbal);
        CHECK(sent[device.get()].size() == afterGrant + 2);
        b->OnTeleopTimeout(0); // timer snapshot from before the current grant
        CHECK(device->IsController("seatB"));
        b->OnTeleopTimeout();
        CHECK(!device->IsController("seatB"));
        confirm();
        b->deliver(claim);
        CHECK(device->IsController("seatB"));
        const auto sweep = NowMillis() + 1001;
        CHECK(b->IsTeleopTimeout(sweep, 1000));
        b->OnTeleopTimeout(sweep);
        CHECK(!device->IsController("seatB"));
        CHECK(device->frame(SimStopFrame::Request).reason == ESTOP_TIMEOUT);
        const auto stoppedCount = sent[device.get()].size();
        b->OnTeleopTimeout(sweep);
        CHECK(sent[device.get()].size() == stoppedCount);
        confirm();
        const auto oldAck = ack, oldSample = sample;
        device->DisConnected();
        device = std::make_shared<Peer>(true);
        device->join("sim");
        CHECK(device->GetRoleState() == PUSHER);
        CHECK(device->frame(SimStopFrame::Request).epoch != oldAck.epoch);
        device->deliver(oldAck); device->deliver(oldSample);
        b->deliver(claim);
        CHECK(!device->IsController("seatB"));
    }
    a->DisConnected(); b->DisConnected(); device->DisConnected();
    std::cout << (guarded ? "HANDOFF PASS" : "LEGACY PASS") << "\n";
}
