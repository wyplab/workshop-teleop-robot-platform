#include "ENET/RobotSim/SimStopResponder.h"
#include <iostream>
#include <limits>
#include <string>

#define EXPECT(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x "\n"; return 1; } } while(0)
int main(int argc, char** argv) {
    EXPECT(argc == 2);
    const std::string scenario(argv[1]);
    SimHandoff gate;
    TeleopSafety safety;
    SimRobot model;
    SimStopResponder endpoint;
    SimStopFrame req = gate.begin(ESTOP_OPERATOR, 10), ack, probe, sample, scratch;
    auto step = [&] {
        const auto out = safety.GetOutput();
        model.Step(.02f, out.linear, out.angular, out.pan_rate, out.tilt_rate, out.estop, out.reason);
    };
    if (scenario == "no_hardware_model") {
        EXPECT(!endpoint.receive(req, safety, model, false, ack));
        EXPECT(!safety.GetOutput().estop && !gate.ready(20));
        return 0;
    }
    if (scenario == "invalid_release") {
        safety.StopAndLatch(ESTOP_CTRL_LOST);
        safety.OnEstop(42, ESTOP_NONE, 10);
        EXPECT(safety.GetOutput().estop && safety.GetOutput().reason == ESTOP_CTRL_LOST);
        return 0;
    }
    EXPECT(endpoint.receive(req, safety, model, true, ack));
    EXPECT(!gate.consume(11));
    if (scenario == "delayed_ack") {
        EXPECT(!gate.accept(ack, 311) && !gate.consume(311));
        return 0;
    }
    if (scenario == "retry_stop") {
        EXPECT(gate.poll(311, scratch) && scratch.request > req.request);
        EXPECT(!gate.accept(ack, 312));
        EXPECT(endpoint.receive(scratch, safety, model, true, ack));
        EXPECT(gate.accept(ack, 313) && !gate.ready(313));
        return 0;
    }
    if (scenario == "bad_frame") {
        auto bad = ack; bad.version = 2;
        EXPECT(!gate.accept(bad, 12));
        bad = ack; --bad.len;
        EXPECT(!gate.accept(bad, 13));
        bad = ack; bad.phase = SimStopFrame::Observation;
        EXPECT(!gate.accept(bad, 14) && !gate.ready(14));
        return 0;
    }
    if (scenario == "wrong_session") {
        SimHandoff another;
        const auto fresh = another.begin(ESTOP_OPERATOR, 11);
        EXPECT(fresh.epoch != req.epoch && fresh.request == req.request);
        EXPECT(!another.accept(ack, 14));
        return 0;
    }
    EXPECT(gate.accept(ack, 20) && !gate.ready(20));
    if (scenario == "ack_only") {
        EXPECT(!gate.accept(ack, 21) && !gate.consume(21));
        return 0;
    }
    step(); // Even a stopped sample before the new challenge is insufficient.
    EXPECT(gate.poll(30, probe) && probe.phase == SimStopFrame::Probe);
    EXPECT(!endpoint.receive(probe, safety, model, true, scratch));
    EXPECT(!endpoint.afterStep(model, safety, sample));
    step();
    EXPECT(endpoint.afterStep(model, safety, sample));
    if (scenario == "post_probe_step") {
        EXPECT(gate.accept(sample, 50) && gate.consume(51));
        EXPECT(!gate.consume(52));
    } else if (scenario == "lost_probe") {
        EXPECT(gate.poll(331, scratch) && scratch.phase == SimStopFrame::Request);
        EXPECT(!gate.accept(sample, 332) && !gate.ready(332));
    } else if (scenario == "stale_observation") {
        EXPECT(gate.accept(sample, 300));
        EXPECT(gate.ready(330) && !gate.consume(331)); // age from probe, not receipt
    } else if (scenario == "still_moving") {
        sample.angular = 0.1f;
        EXPECT(gate.accept(sample, 40) && !gate.consume(40));
    } else if (scenario == "invalid_step") {
        sample.step = ack.step;
        EXPECT(!gate.accept(sample, 40) && !gate.ready(40));
    } else if (scenario == "duplicate") {
        EXPECT(gate.accept(sample, 40));
        EXPECT(!gate.accept(sample, 320) && !gate.ready(331));
    } else if (scenario == "retry_grant") {
        EXPECT(gate.accept(sample, 40) && gate.ready(40));
        EXPECT(gate.poll(80, probe));
        EXPECT(!endpoint.receive(probe, safety, model, true, scratch));
        step(); EXPECT(endpoint.afterStep(model, safety, sample));
        sample.linear = std::numeric_limits<float>::quiet_NaN();
        EXPECT(!gate.accept(sample, 90) && !gate.ready(90));
        EXPECT(gate.poll(110, probe));
        EXPECT(!endpoint.receive(probe, safety, model, true, scratch));
        step(); EXPECT(endpoint.afterStep(model, safety, sample));
        EXPECT(gate.accept(sample, 120) && gate.consume(120));
        EXPECT(!gate.consume(121));
    } else return 2;
    return 0;
}
