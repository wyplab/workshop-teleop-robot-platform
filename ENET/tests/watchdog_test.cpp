// Deterministic unit test. No sockets, ROS, real timers or hardware.
#include "ENET/RobotSim/TeleopSafety.h"
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {
using S = TeleopSafety;
bool zero(const S::Output& o) {
    return o.linear == 0 && o.angular == 0 && o.pan_rate == 0 && o.tilt_rate == 0;
}
bool timeout(const S::Output& o) {
    return o.estop && o.reason == ESTOP_TIMEOUT && zero(o);
}
void pairAtZero(S& s) {
    s.OnVelocity(1, 0, .25f, .5f, 0);
    s.OnGimbal(2, 0, 4, 2, 0);
}
bool continuous(bool velocity, bool gimbal) {
    S s;
    pairAtZero(s);
    for (int t = 20; t <= 520; t += 20) {
        if (velocity) s.OnVelocity(t, t, .25f, .5f, t);
        if (gimbal) s.OnGimbal(t + 1, t, 4, 2, t);
        s.CheckWatchdog(t);
        const auto o = s.GetOutput();
        if (t <= 500 || (velocity && gimbal)) {
            if (o.estop || o.linear != .25f || o.angular != .5f ||
                o.pan_rate != 4 || o.tilt_rate != 2) return false;
        } else if (!timeout(o)) return false;
    }
    return true;
}
}
int main() {
    std::vector<std::string> failures;
    int total = 0;
    auto check = [&](const char* name, bool ok) {
        ++total;
        if (!ok) failures.push_back(name);
    };
    check("normal", continuous(true, true));
    check("both_lost", continuous(false, false));
    check("vel_lost", continuous(false, true));
    check("gimbal_lost", continuous(true, false));
    {
        S s;
        check("idle", !s.CheckWatchdog(5000) && !s.GetOutput().estop && zero(s.GetOutput()));
    }
    {
        S s;
        s.OnVelocity(1, 0, .25f, 0, 0);
        check("boundary", !s.CheckWatchdog(500) && s.CheckWatchdog(501) && timeout(s.GetOutput()));
    }
    {
        S s;
        s.OnVelocity(1, 0, .25f, 0, 0);
        s.OnVelocity(2, 501, .25f, 0, 501); // arrives before the next periodic check
        s.CheckWatchdog(520);
        check("late", timeout(s.GetOutput()));
    }
    {
        S s;
        s.OnGimbal(2, 0, 1, 2, 0);
        const bool rejected = !s.OnGimbal(2, 490, 5, 6, 490) &&
            !s.OnGimbal(1, 495, 5, 6, 495) &&
            !s.OnGimbal(3, 498, std::numeric_limits<float>::quiet_NaN(), 1, 498);
        check("invalid", rejected && s.CheckWatchdog(501) && timeout(s.GetOutput()));
    }
    {
        S s;
        pairAtZero(s);
        s.CheckWatchdog(510);
        s.OnVelocity(3, 520, .25f, 0, 520);
        const bool latched = timeout(s.GetOutput());
        s.OnEstop(ESTOP_RELEASED, ESTOP_OPERATOR, 530);
        const bool empty = !s.GetOutput().estop && zero(s.GetOutput());
        s.OnVelocity(4, 540, .25f, 0, 540);
        check("retry", latched && empty && !s.CheckWatchdog(560) &&
                       s.GetOutput().linear == .25f && s.CheckWatchdog(1041) && timeout(s.GetOutput()));
    }
    {
        S s;
        pairAtZero(s);
        s.StopAndLatch(ESTOP_VIDEO_LOST);
        s.OnGimbal(5, 200, 4, 2, 200);
        s.CheckWatchdog(800);
        const auto o = s.GetOutput();
        check("video_latch", o.estop && o.reason == ESTOP_VIDEO_LOST && zero(o));
    }
    std::cout << (failures.empty() ? "PASS " : "FAIL ") << total - int(failures.size()) << "/" << total;
    for (const auto& name : failures) std::cout << ' ' << name;
    std::cout << '\n';
    return failures.empty() ? 0 : 1;
}
