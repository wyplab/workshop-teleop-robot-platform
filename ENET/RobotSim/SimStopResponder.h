#pragma once
#include "../SigServer/SimHandoff.h"
#include "SimRobot.h"
#include "TeleopSafety.h"

// One instance per RobotSigConnection. Probe and step run on different
// threads. Copy results out before doing any I/O.
class SimStopResponder
{
public:
    bool receive(const SimStopFrame& msg, TeleopSafety& safety, const SimRobot& model,
                 bool simulated, SimStopFrame& ack) {
        if (!simulated || !msg.valid()) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        if (msg.phase == SimStopFrame::Request && !msg.probe) {
            if (epoch_ && (msg.epoch != epoch_ || msg.request <= request_)) return false;
            epoch_ = msg.epoch;
            request_ = msg.request;
            probe_ = 0;
            waiting_ = false;
            safety.StopAndLatch(msg.reason);
            ack = msg;
            ack.phase = SimStopFrame::Ack;
            ack.step = model.GetSnapshot().step;
            ack.latched = safety.GetOutput().estop ? 1 : 0;
            return true;
        }
        if (msg.phase == SimStopFrame::Probe && msg.epoch == epoch_ &&
            msg.request == request_ && msg.probe > probe_) {
            probe_ = msg.probe;
            floor_ = model.GetSnapshot().step;
            pending_ = msg;
            waiting_ = true;
        }
        return false;
    }

    bool afterStep(const SimRobot& model, const TeleopSafety& safety, SimStopFrame& sample) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!waiting_) return false;
        const auto snap = model.GetSnapshot();
        if (snap.step <= floor_) return false;
        waiting_ = false;
        sample = pending_;
        sample.phase = SimStopFrame::Observation;
        sample.latched = (snap.estop && safety.GetOutput().estop) ? 1 : 0;
        sample.step = snap.step;
        sample.linear = snap.linear;
        sample.angular = snap.angular;
        return true;
    }
private:
    std::mutex mutex_;
    uint64_t epoch_ = 0, request_ = 0, probe_ = 0, floor_ = 0;
    bool waiting_ = false;
    SimStopFrame pending_;
};
