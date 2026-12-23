// Lesson 07: deterministic synthetic times in ms. No network, ROS or devices.
#include "ENET/RobotSim/TeleopSafety.h"
#include "ENET/SigServer/SimCommandWindow.h"
#include "ENET/SigServer/SimHandoff.h"
#include "ECloudAssistant/Puller/UI/PlaybackHealth.h"
#include <iostream>
#define REQUIRE(x) do { if (!(x)) { std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n'; return 1; } } while (0)

static bool stopped(const TeleopSafety::Output& o, int reason) {
    return o.estop && o.reason == reason && o.linear == 0 && o.angular == 0 &&
           o.pan_rate == 0 && o.tilt_rate == 0;
}

int main() {
    using W = SimCommandWindow;
    using C = W::Channel;
    using R = W::Result;
    // Case A: both channels start. Only velocity continues, including at t=520.
    TeleopSafety local;
    W window;
    window.grant(0);
    REQUIRE(window.receive(C::Gimbal, 1, 0) == R::Accepted);
    REQUIRE(local.OnGimbal(1, 0, 7, 2, 0));
    for (int t = 0; t <= 1000; t += 20) {
        const auto seq = static_cast<uint32_t>(t / 20 + 2);
        REQUIRE(window.receive(C::Velocity, seq, t) == R::Accepted);
        REQUIRE(local.OnVelocity(seq, t, .4f, 0, t));
        const auto o = local.GetOutput();
        if (t <= 500) REQUIRE(!o.estop && o.pan_rate == 7 && o.linear == .4f);
        else REQUIRE(stopped(o, ESTOP_TIMEOUT));
        // The receive path has already checked the previous timestamps.
        REQUIRE(!local.CheckWatchdog(t));
        if (t == 500 || t == 520 || t == 1000)
            std::cout << "A t=" << t << " seq=" << o.last_seq << " stop=" << o.estop
                      << " v=" << o.linear << " pan=" << o.pan_rate << " sweep=0\n";
    }
    REQUIRE(!window.expired(1000) && window.expired(1001));
    REQUIRE(window.receive(C::Gimbal, 53, 1001) == R::TimedOut);
    std::cout << "A t=1001 window=TimedOut\n";

    // Case B: no initial gimbal. Grant and first reception have different semantics.
    TeleopSafety single;
    W first;
    first.grant(0);
    for (int t = 0; t <= 1000; t += 20) {
        const uint32_t seq = t / 20 + 1;
        REQUIRE(first.receive(C::Velocity, seq, t) == R::Accepted);
        REQUIRE(single.OnVelocity(seq, t, .4f, 0, t));
    }
    REQUIRE(!single.CheckWatchdog(1001) && !single.GetOutput().estop);
    REQUIRE(first.expired(1001));
    std::cout << "B t=1001 local=clear window=expired\n";

    // Case C: no arrival to discover expiry. Only the first sweep reports a transition.
    TeleopSafety quiet;
    REQUIRE(quiet.OnVelocity(1, 20, .4f, 0, 20));
    REQUIRE(!quiet.CheckWatchdog(520) && quiet.CheckWatchdog(521));
    REQUIRE(!quiet.CheckWatchdog(522) && stopped(quiet.GetOutput(), ESTOP_TIMEOUT));
    quiet.StopAndLatch(ESTOP_VIDEO_LOST);
    REQUIRE(stopped(quiet.GetOutput(), ESTOP_VIDEO_LOST));
    quiet.OnEstop(ESTOP_RELEASED, ESTOP_OPERATOR, 540);
    const auto empty = quiet.GetOutput();
    REQUIRE(!empty.estop && empty.reason == ESTOP_NONE && empty.linear == 0 &&
            empty.angular == 0 && empty.pan_rate == 0 && empty.tilt_rate == 0);
    REQUIRE(!quiet.CheckWatchdog(5000));
    std::cout << "C sweep=0,1,0 reason=TIMEOUT->VIDEO_LOST release=zero\n";

    // Case D: feed handcrafted responses to the real server state machine.
    SimHandoff gate;
    auto ack = gate.begin(ESTOP_CTRL_LOST, 10);
    ack.phase = SimStopFrame::Ack;
    ack.latched = 1;
    ack.step = 40;
    REQUIRE(gate.accept(ack, 20) && !gate.ready(20));
    SimStopFrame obs;
    REQUIRE(gate.poll(30, obs));
    obs.phase = SimStopFrame::Observation;
    obs.latched = 1;
    obs.step = 41;
    REQUIRE(gate.accept(obs, 50));
    SimStopFrame next;
    REQUIRE(gate.poll(130, next) && next.probe > obs.probe);
    REQUIRE(gate.ready(130) && gate.ready(330) && !gate.ready(331));
    REQUIRE(!gate.accept(obs, 332));
    next.phase = SimStopFrame::Observation;
    next.latched = 1;
    next.step = 42;
    REQUIRE(gate.accept(next, 340) && gate.consume(340) && !gate.consume(341));
    std::cout << "D ready@130,330,331=1,1,0 renewed@340 once\n";

    PlaybackHealth display;
    display.begin(0);
    REQUIRE(!display.check(4999, false) && display.check(5000, false));
    display.begin(6000);
    REQUIRE(display.drawn(6050));
    REQUIRE(!display.check(8049, false) && display.check(8050, false));
    std::cout << "E first=5000 gap=2000\nLESSON07 PASS\n";
}
