#pragma once
#include <cstdint>

// One control connection; access serialized by the puller's motion_mutex_.
// A grant starts new receiver-clock deadlines, NOT a new sender sequence space.
// The Qt sender publishes BOTH channels every period (including zero values).
class SimCommandWindow {
public:
    enum class Channel { Velocity, Gimbal };
    enum class Result { Accepted, Rejected, TimedOut };
    static constexpr int64_t timeoutMs = 1000;

    void grant(int64_t now) {
        velocity_.received = gimbal_.received = now;
        armed_ = true;
    }

    bool expired(int64_t now, int64_t limit = timeoutMs) const {
        return armed_ && (now - velocity_.received > limit || now - gimbal_.received > limit);
    }

    bool disarm() {
        const bool wasArmed = armed_;
        armed_ = false;
        return wasArmed;
    }

    Result receive(Channel channel, uint32_t seq, int64_t now) {
        if (!armed_) return Result::Rejected;
        // Check before updating either timestamp: a late packet must not
        // hide an expired channel between two periodic watchdog sweeps.
        if (expired(now)) return Result::TimedOut;
        Track& track = channel == Channel::Velocity ? velocity_ : gimbal_;
        if (!seq || seq <= track.high || now < track.received) return Result::Rejected;
        track.high = seq;
        track.received = now;
        return Result::Accepted;
    }

private:
    struct Track {
        uint32_t high = 0;
        int64_t received = 0;
    };
    Track velocity_, gimbal_;
    bool armed_ = false;
};
