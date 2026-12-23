#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../ECloudAssistant/Puller/UI/PlaybackHealth.h"
#include <cassert>
#include <cstdio>
int main(){
    PlaybackHealth h;
    assert(!h.check(10000,false) && !h.drawn(1));
    h.begin(0);
    assert(!h.check(4999,false) && h.check(5000,false));
    assert(!h.drawn(5001) && !h.check(5002,false));
    h.cooldown(5000);
    assert(!h.due(5249) && h.due(5250));
    for(int i=0;i<8;i++){ h.begin(0); assert(h.check(1,true)); h.cooldown(1); }
    assert(h.retry==4001);
    h.begin(6000); assert(h.drawn(6050) && !h.drawn(6060));
    assert(!h.check(8059,false) && h.check(8060,false));
    h.cooldown(8060);
    assert(h.retry==8310);
    h.reset();
    assert(!h.due(10000) && h.state==PlaybackHealth::Idle);
    std::puts("PLAYBACK PASS first-frame/draw-gap/retry/reset");
}
