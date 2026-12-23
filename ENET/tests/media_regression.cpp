#include "../EdoyunNet/BufferWriter.h"
#include "../RtmpServer/AsyncRecorder.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <sys/stat.h>
#include "../EdoyunNet/TcpConnection.h"
class Subscriber : public TcpConnection {
public:
    using TcpConnection::TcpConnection;
    using TcpConnection::SendStream;
};
#include <cstdlib>
#include <sys/socket.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <chrono>
#include <sys/resource.h>
#include <csignal>
#include <filesystem>

static void queueLimits() {
    int fd[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
    BufferWriter queue(3, 8);
    assert(queue.Append("abcde", 5, 1));
    assert(!queue.Append("12345", 5));
    assert(queue.Append("1234", 4) && queue.PendingBytes() == 8);
    assert(!queue.Append("a", 1) && queue.Size() == 2);
    assert(queue.Send(fd[0]) >= 0 && queue.PendingBytes() == 0);
    char bytes[8];
    assert(recv(fd[1], bytes, 8, MSG_WAITALL) == 8 && std::string(bytes, 8) == "bcde1234");
    for (int i = 0; i < 3; ++i) assert(queue.Append("x", 1));
    assert(!queue.Append("x", 1));
    close(fd[1]);
    assert(queue.Send(fd[0]) < 0);
    close(fd[0]);
}

static void partialWrite() {
    int fd[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fd) == 0);
    int buf = 4096;
    assert(setsockopt(fd[0], SOL_SOCKET, SO_SNDBUF, &buf, sizeof(buf)) == 0);
    std::string payload(65536, 'a');
    BufferWriter queue(2, payload.size());
    assert(queue.Append(payload.data(), payload.size()));
    int sent = queue.Send(fd[0]);
    assert(sent > 0 && queue.PendingBytes() == payload.size() - sent);
    assert(queue.Send(fd[0]) == 0 && queue.PendingBytes() == payload.size() - sent);
    assert(queue.Append(payload.data(), sent));
    assert(!queue.Append("x", 1));
    close(fd[0]);
    close(fd[1]);
}

static void isolation(bool expire) {
    TaskScheduler scheduler;
    int slow[2], fast[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, slow) == 0);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fast) == 0);
    auto stuck = std::make_shared<Subscriber>(&scheduler, slow[0]);
    auto healthy = std::make_shared<Subscriber>(&scheduler, fast[0]);
    std::shared_ptr<char> block(new char[65536]{}, std::default_delete<char[]>());
    if (expire) {
        for (int i = 0; i < 12; ++i) assert(stuck->SendStream(block, 65536));
        std::this_thread::sleep_for(std::chrono::milliseconds(2050));
        assert(!stuck->SendStream(block, 1));
    } else {
        unsigned sent = 0;
        while (sent < 160 && stuck->SendStream(block, 65536)) ++sent;
        assert(sent > 0 && sent < 160);
    }
    assert(healthy->SendStream(block, 5));
    char bytes[5];
    assert(recv(fast[1], bytes, 5, MSG_WAITALL) == 5);
    close(slow[1]);
    close(fast[1]);
}

static auto packet(unsigned char t) {
    return std::shared_ptr<char>(new char[6]{0x17, char(t), 0, 0, 0, 1}, std::default_delete<char[]>());
}

static void recording(const std::string& scenario) {
    char dir[] = "/tmp/mediaXXXXXX";
    assert(mkdtemp(dir) && chdir(dir) == 0);
    if (scenario == "disk_limit") {
        // Constrain this test process only. A buffered write may fail at flush.
        std::signal(SIGXFSZ, SIG_IGN);
        rlimit limit{16, 16};
        assert(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        AsyncRecorder recorder;
        assert(recorder.Open("full.flv", 0));
        recorder.WriteMediaPacket(9, 0, packet(1), 6);
        recorder.Close();
        assert(recorder.Failed() && !std::filesystem::exists("full.idx"));
    } else if (scenario == "overflow") {
        AsyncRecorder recorder(6);
        assert(recorder.Open("gap.flv", 0));
        recorder.WriteMediaPacket(9, 0, packet(1), 6);
        recorder.WriteMediaPacket(9, 1, std::shared_ptr<char>(new char[7]{}, std::default_delete<char[]>()), 7);
        recorder.WriteMediaPacket(9, 2, packet(1), 6);
        recorder.Close();
        assert(recorder.Failed() && std::filesystem::file_size("gap.flv") == 13 + 15 + 6);
    } else if (scenario == "index_failure") {
        AsyncRecorder bad;
        assert(!bad.Open("missing/fail.flv", 0) && bad.Failed());
        assert(mkdir("blocked.idx.tmp", 0700) == 0);
        AsyncRecorder blocked;
        assert(blocked.Open("blocked.flv", 0));
        blocked.WriteMediaPacket(9, 0, packet(1), 6);
        blocked.Close();
        assert(blocked.Failed() && !std::filesystem::exists("blocked.idx"));
    } else {
        assert(scenario == "rotation");
        AsyncRecorder recorder;
        assert(recorder.Open("test.flv", 1000));
        recorder.WriteMediaPacket(0x18, 0, packet(0), 6);
        for (unsigned i = 0; i < 4; ++i) recorder.WriteMediaPacket(9, i * 500, packet(1), 6);
        recorder.Close();
        recorder.Close();
        assert(!recorder.Failed());
        std::ifstream in("test.idx");
        std::string idx((std::istreambuf_iterator<char>(in)), {});
        assert(idx.find("SEGMENT 1 1000 1500") != std::string::npos);
        assert(idx.find("KF 1 1000 0") != std::string::npos);
        AsyncRecorder collision;
        assert(!collision.Open("test_seg000.flv", 0));
    }
    assert(chdir("/") == 0);
    std::filesystem::remove_all(dir);
}

int main(int argc, char** argv) {
    assert(argc == 2);
    std::string scenario = argv[1];
    if (scenario == "queue") queueLimits();
    else if (scenario == "partial") partialWrite();
    else if (scenario == "slow" || scenario == "timeout") isolation(scenario == "timeout");
    else recording(scenario);
}
