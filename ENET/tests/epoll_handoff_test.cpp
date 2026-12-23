// Linux only. SigSvr runs in its own process; no transport substitution.
// Only the camera provider is replaced. This binary cannot open a real device.
#include "ENET/RobotSim/RobotSigClient.h"
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>

RobotCameraPusher::RobotCameraPusher(int,int,int,SnapshotProvider,FrameProvider,
                                     std::shared_ptr<const WorkshopWorld>) {}
RobotCameraPusher::~RobotCameraPusher() = default;
bool RobotCameraPusher::Start(const std::string&) { std::abort(); }
void RobotCameraPusher::Stop() {}
bool RobotCameraPusher::StartLocalRecord(const std::string&) { std::abort(); }
void RobotCameraPusher::StopLocalRecord() { std::abort(); }
bool RobotCameraPusher::IsLocalRecording() const { return false; }
std::string RobotCameraPusher::LocalRecordPath() const { return {}; }

#define REQUIRE(x) do {if (!(x)) throw std::runtime_error(std::string("line ")+std::to_string(__LINE__)+": " #x);}while(0)

namespace {
bool telemetry=false;
sockaddr_in local(uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(port);
    return a;
}

struct Server {
    pid_t pid = -1;
    uint16_t port;
    explicit Server(const char* path) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        REQUIRE(s >= 0);
        auto address = local(0);
        socklen_t len = sizeof(address);
        REQUIRE(bind(s, reinterpret_cast<sockaddr*>(&address), len) == 0);
        REQUIRE(getsockname(s, reinterpret_cast<sockaddr*>(&address), &len) == 0);
        port = ntohs(address.sin_port);
        close(s);
        auto text = std::to_string(port);
        pid = fork();
        REQUIRE(pid >= 0);
        if (!pid) {
            setenv("TELEOP_SIM_HANDOFF", "1", 1);
            execl(path, path, "127.0.0.1", text.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
    }
    void finish() {
        REQUIRE(kill(pid, SIGTERM) == 0);
        int status = 0;
        for (int i=0; i<150; ++i) {
            if (waitpid(pid, &status, WNOHANG) == pid) {
                pid = -1;
                REQUIRE(WIFEXITED(status) && WEXITSTATUS(status)==0);
                return;
            }
            usleep(20000);
        }
        throw std::runtime_error("server shutdown timed out");
    }
    ~Server() {
        if (pid > 0) { kill(pid,SIGKILL); waitpid(pid,nullptr,0); }
    }
};

class Seat {
    int fd = -1;
    uint32_t seq = 0;
    std::string label;
    unsigned generation, observation=0;
    void exact(void* buffer, size_t n, int64_t end) {
        auto p = static_cast<char*>(buffer);
        while(n) {
            auto left=end-NowMillis();
            REQUIRE(left>0);
            pollfd desc{fd,POLLIN,0};
            REQUIRE(poll(&desc,1,int(left))>0);
            auto count=recv(fd,p,n,0);
            REQUIRE(count>0);
            p+=count;
            n-=size_t(count);
        }
    }
    template<class T> void sendPacket(const T& p) {
        REQUIRE(p.len==sizeof(p));
        size_t done=0;
        while(done<sizeof(p)) {
            auto n=send(fd,reinterpret_cast<const char*>(&p)+done,sizeof(p)-done,MSG_NOSIGNAL);
            REQUIRE(n>0);
            done+=size_t(n);
        }
    }
    template<class T> T readUntil(int64_t end) {
        T wanted;
        for (;;) {
            packet_head h;
            exact(&h,sizeof(h),end);
            REQUIRE(h.len>=sizeof(h) && h.len<=8192);
            std::vector<char> body(h.len-sizeof(h));
            exact(body.data(),body.size(),end);
            if (h.cmd==OBTAINSTREAM) {
                ObtainStreamReply_body ack;
                REQUIRE(h.len==sizeof(ack));
                std::memcpy(reinterpret_cast<char*>(&ack)+sizeof(h),body.data(),body.size());
                REQUIRE(ack.result==SUCCESSFUL);
            }
            if(h.cmd!=wanted.cmd) continue;
            REQUIRE(h.len==sizeof(wanted));
            std::memcpy(reinterpret_cast<char*>(&wanted)+sizeof(h),body.data(),body.size());
            return wanted;
        }
    }
public:
    Seat(uint16_t port,const char* id,unsigned epoch=1) : label(id), generation(epoch) {
        auto addr=local(port);
        auto end=NowMillis()+3500;
        for (;;) {
            fd=socket(AF_INET,SOCK_STREAM,0);
            REQUIRE(fd>=0);
            if(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0) break;
            close(fd); fd=-1;
            REQUIRE(NowMillis()<end);
            usleep(25000);
        }
        int one=1;
        REQUIRE(setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one))==0);
        Join_body join;
        join.SetId(id);
        sendPacket(join);
        REQUIRE(readUntil<JoinReply_body>(NowMillis()+2500).result==SUCCESSFUL);
    }
    Seat(const Seat&)=delete;
    ~Seat(){ disconnect(); }
    void disconnect() {
        if(fd>=0){shutdown(fd,SHUT_RDWR);close(fd);fd=-1;}
    }
    void subscribe() {
        ObtainStream_body req;
        req.SetId("sim5");
        sendPacket(req);
        auto reply=readUntil<PlayStream_body>(NowMillis()+3500);
        REQUIRE(reply.result==SUCCESSFUL && reply.GetstreamAddres()=="rtmp://127.0.0.1:1935/live/sim5");
    }
    RobotState_body next() {
        auto state=readUntil<RobotState_body>(NowMillis()+2000);
        // Observer sequence belongs to this seat, not the robot's command stream.
        if (telemetry) {
            std::printf("SAMPLE sim5 %s %u %u %u %u %u %u\n", label.c_str(), generation,
                ++observation, unsigned(state.is_controller), unsigned(state.estop),
                unsigned(state.reason), unsigned(state.last_seq));
        }
        return state;
    }
    void request() {
        Estop_body claim;
        claim.state=ESTOP_RELEASED;
        sendPacket(claim);
    }
    void take() {
        for(int i=0;i<18;i++) {
            request();
            auto s=next();
            if(s.is_controller && s.estop==ESTOP_RELEASED) return;
        }
        throw std::runtime_error("explicit claim not confirmed");
    }
    void drive(bool velocity, bool gimbal) {
        if(velocity) {
            Velocity_body v;
            v.seq=++seq; v.timestamp=NowMillis(); v.linear=0.12f;
            sendPacket(v);
        }
        if(gimbal) {
            Gimbal_body g;
            g.seq=++seq; g.timestamp=NowMillis(); g.pan=2.0f;
            sendPacket(g);
        }
    }
    void moving() {
        const auto floor=seq;
        for(int i=0;i<8;i++) {
            drive(true,true);
            auto s=next();
            if(s.is_controller && s.estop==ESTOP_RELEASED && s.linear>0 && s.last_seq>floor) return;
        }
        throw std::runtime_error("fresh simulated motion missing");
    }
    void stopped(uint8_t reason) {
        for(int i=0;i<18;i++) {
            auto s=next();
            if(!s.is_controller && s.estop==ESTOP_TRIGGERED && s.reason==reason &&
               s.linear==0 && s.angular==0) return;
        }
        throw std::runtime_error("stop telemetry missing");
    }
    void lose(bool velocity) {
        moving();
        auto before=seq;
        bool otherUpdated=false;
        for(int i=0;i<20;i++) {
            drive(!velocity,velocity);
            auto s=next();
            if(s.estop==ESTOP_RELEASED && s.is_controller && s.last_seq>before)
                otherUpdated=true;
            if(s.estop==ESTOP_TRIGGERED && s.reason==ESTOP_TIMEOUT &&
               !s.is_controller && s.linear==0 && s.angular==0) {
                REQUIRE(otherUpdated);
                std::printf("CHANNEL PASS missing=%s other=fresh stopped=1 owner=0\n",
                            velocity?"velocity":"gimbal");
                return;
            }
        }
        throw std::runtime_error("missing single-channel timeout");
    }
};
}

int main(int argc,char** argv) try {
    telemetry = argc==3 && std::string(argv[2])=="--telemetry";
    REQUIRE(argc==2 || telemetry);
    std::setvbuf(stdout,nullptr,_IOLBF,0);
    std::signal(SIGPIPE,SIG_IGN);
    Server server(argv[1]);
    {
        Seat a(server.port,"seatA");
        RobotSigClient::Config config;
        config.sig_port=server.port; config.code="sim5"; config.no_video=true;
        RobotSigClient robot(config);
        Seat reservation(server.port,"sim5");
        robot.Start();
        const auto rejectEnd=NowMillis()+3000;
        while(!robot.RejectedJoins() && NowMillis()<rejectEnd) usleep(10000);
        REQUIRE(robot.RejectedJoins()>0 && !robot.IsRegistered());
        reservation.disconnect();
        // Wait for the actual registration result, never infer readiness from sleep.
        const auto end=NowMillis()+4500;
        while(!robot.IsRegistered() && NowMillis()<end) usleep(10000);
        REQUIRE(robot.IsRegistered());
        puts("JOIN RETRY PASS rejected_then_registered=1");
        a.subscribe();
        Seat b(server.port,"seatB");
        b.subscribe();
        a.take();
        a.moving();
        b.request();
        b.drive(true,true);
        a.moving();
        REQUIRE(!b.next().is_controller);
        puts("OWNER PASS observer_denied=1");
        a.disconnect();
        b.stopped(ESTOP_CTRL_LOST);
        Seat rejoined(server.port,"seatA",2);
        // No subscribe or claim request: telemetry must resume in observer mode.
        auto s=rejoined.next();
        REQUIRE(!s.is_controller && s.estop==ESTOP_TRIGGERED && s.linear==0 && s.angular==0);
        puts("RECONNECT PASS subscription=restored owner=0");
        b.take();
        b.lose(true);
        rejoined.take();
        rejoined.lose(false);
        b.take();
        b.moving();
        puts("RECOVERY PASS fresh_claim=1");
        b.disconnect();
        rejoined.stopped(ESTOP_CTRL_LOST);
        rejoined.disconnect();
        robot.Stop();
        REQUIRE(!robot.IsRegistered());
    }
    server.finish();
    puts("EPOLL PASS seats=2 reconnect=1 channel_timeouts=2 clean_exit=1");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"EPOLL FAIL %s\n",e.what());
    return 1;
}
