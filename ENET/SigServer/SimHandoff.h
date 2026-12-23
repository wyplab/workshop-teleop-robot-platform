#pragma once
#include "define.h"
#include <atomic>
#include <cmath>

// SigSvr <-> RobotSim only. Same packed, native-endian convention as define.h.
// Do not infer a physical stop from these messages.
#pragma pack(push, 1)
struct SimStopFrame : packet_head
{
    enum Phase : uint8_t { Request = 1, Ack, Probe, Observation };
    uint8_t version = 1;
    uint8_t phase = 0;
    uint8_t reason = ESTOP_NONE;
    uint8_t latched = 0;
    uint64_t epoch = 0;
    uint64_t request = 0;
    uint64_t probe = 0;
    uint64_t step = 0;
    float linear = 0;
    float angular = 0;

    SimStopFrame() { len = sizeof(SimStopFrame); cmd = SIM_STOP; }
    bool valid() const {
        return len == sizeof(SimStopFrame) && cmd == SIM_STOP && version == 1 &&
               epoch && request && reason >= ESTOP_OPERATOR && reason <= ESTOP_VIDEO_LOST;
    }
};
#pragma pack(pop)
static_assert(sizeof(SimStopFrame) == 48, "unexpected packed stop frame");

// Per publishing connection. Caller serializes operations with ctrl_mutex_.
// Times are server monotonic ms only; no subtraction across hosts.
class SimHandoff
{
public:
    SimHandoff() {
        static std::atomic<uint64_t> epochs(0);
        epoch_ = ++epochs;
    }
    SimHandoff(const SimHandoff&) = delete;
    SimHandoff& operator=(const SimHandoff&) = delete;

    void reset() {
        pending_ = acknowledged_ = waiting_ = stopped_ = false;
    }

    SimStopFrame begin(uint8_t reason, int64_t now) {
        reset();
        pending_ = true;
        frame_ = SimStopFrame();
        frame_.phase = SimStopFrame::Request;
        frame_.reason = reason;
        frame_.epoch = epoch_;
        frame_.request = ++requests_;
        sent_ = now;
        lastStep_ = 0;
        return frame_;
    }

    // Both a lost ACK and a lost probe force a new stop ID. Delayed replies
    // can never renew a newer lease. The timer runs outside the registry lock.
    bool poll(int64_t now, SimStopFrame& out) {
        if (!pending_) return false;
        if (now < sent_ || now - sent_ > maxAgeMs) {
            out = begin(frame_.reason, now);
            return true;
        }
        if (!acknowledged_ || waiting_) return false;
        frame_.phase = SimStopFrame::Probe;
        ++frame_.probe;
        waiting_ = true;
        sent_ = now;
        out = frame_;
        return true;
    }

    bool accept(const SimStopFrame& in, int64_t now) {
        if (!pending_ || !in.valid() || in.epoch != epoch_ ||
            in.request != frame_.request || in.reason != frame_.reason ||
            now < sent_ || now - sent_ > maxAgeMs) return false;
        if (!acknowledged_) {
            if (in.phase != SimStopFrame::Ack || in.probe || in.latched != 1) return false;
            acknowledged_ = true;
            lastStep_ = in.step;
            return true; // No motion evidence yet.
        }
        if (in.phase != SimStopFrame::Observation || !waiting_ ||
            in.probe != frame_.probe) return false;
        waiting_ = false;
        stopped_ = false;
        if (in.step <= lastStep_ || in.latched != 1 ||
            !std::isfinite(in.linear) || !std::isfinite(in.angular)) return false;
        lastStep_ = in.step;
        // The simulator sets both velocities to exactly zero when latched.
        stopped_ = in.linear == 0.0f && in.angular == 0.0f;
        proofAt_ = sent_; // age includes return-path delay, not just time in cache
        return true;
    }

    bool ready(int64_t now) const {
        return pending_ && acknowledged_ && stopped_ &&
               now >= proofAt_ && now - proofAt_ <= maxAgeMs;
    }
    bool consume(int64_t now) {
        if (!ready(now)) return false;
        reset();
        return true;
    }
    bool acknowledged() const { return pending_ && acknowledged_; }

private:
    enum : int64_t { maxAgeMs = 300 }; // simulation policy, not hardware tuning
    uint64_t epoch_ = 0, requests_ = 0, lastStep_ = 0;
    int64_t sent_ = 0, proofAt_ = 0;
    bool pending_ = false, acknowledged_ = false, waiting_ = false, stopped_ = false;
    SimStopFrame frame_;
};
