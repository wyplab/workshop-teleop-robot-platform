#pragma once
#include <cstdint>
#include <algorithm>

// One instance per tile. All transitions belong to the GUI thread.
// Availability is a media observation, never a command or a grant.
class PlaybackHealth {
public:
    enum State { Idle, Waiting, Playing, Backoff, Failed };
    State state=Idle;
    int64_t start=0, last=0, retry=0;
    unsigned failures=0;
    void reset(){ *this=PlaybackHealth{}; }
    void begin(int64_t now){ start=last=now; state=Waiting; }
    bool drawn(int64_t now){
        if(state!=Waiting && state!=Playing) return false;
        const bool first=state==Waiting;
        state=Playing; last=now; failures=0;
        return first;
    }
    bool check(int64_t now,bool ended){
        if(state!=Playing && state!=Waiting) return false;
        if(!ended && now-last < (state==Waiting?5000:2000)) return false;
        state=Failed;
        return true;
    }
    void cooldown(int64_t now){
        retry=now+(250LL<<(std::min)(failures,4u));
        failures=(std::min)(5u,failures+1);
        state=Backoff;
    }
    bool due(int64_t now) const {return state==Backoff && now>=retry;}
};
