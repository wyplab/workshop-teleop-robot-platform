#include "ENET/SigServer/SimCommandWindow.h"
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x "\n"; return 1; } } while(0)
int main() {
    using W = SimCommandWindow;
    using C = W::Channel;
    using R = W::Result;
    for (const auto first : {C::Velocity, C::Gimbal}) {
        const auto other = first == C::Velocity ? C::Gimbal : C::Velocity;
        W w;
        CHECK(!w.expired(5000));
        CHECK(w.receive(first, 1, 0) == R::Rejected);
        w.grant(10);
        CHECK(w.receive(first, 0, 11) == R::Rejected);
        CHECK(w.receive(first, 11, 15) == R::Accepted);
        CHECK(w.receive(first, 12, 14) == R::Rejected);
        CHECK(w.receive(first, 12, 1010) == R::Accepted);
        CHECK(!w.expired(1010) && w.expired(1011)); // missing initial peer channel
        CHECK(w.receive(other, 3, 1011) == R::TimedOut);
        CHECK(w.disarm() && !w.disarm());
        w.grant(2000);
        CHECK(w.receive(first, 12, 2001) == R::Rejected); // previous grant
        CHECK(w.receive(first, 9, 2002) == R::Rejected);
        CHECK(w.receive(first, 13, 2003) == R::Accepted);
        CHECK(w.receive(other, 3, 2003) == R::Accepted); // independent sequence
        CHECK(w.receive(other, 3, 2900) == R::Rejected); // duplicate cannot renew
        CHECK(w.receive(first, 14, 3003) == R::Accepted);
        CHECK(w.expired(3004));
        CHECK(w.receive(first, 15, 3004) == R::TimedOut); // before periodic sweep
        CHECK(w.disarm());
        w.grant(4000);
        CHECK(!w.expired(3004)); // delayed scheduler snapshot
        for (int i = 1; i <= 120; ++i) {
            CHECK(w.receive(first, 20+i, 4000+i*20) == R::Accepted);
            CHECK(w.receive(other, 20+i, 4000+i*20) == R::Accepted);
        }
        CHECK(!w.expired(7400) && w.expired(7401));
        W fresh;
        fresh.grant(7500);
        CHECK(fresh.receive(first, 1, 7501) == R::Accepted);
    }
    std::cout << "WINDOW PASS channels=2 boundary=1000ms replay=blocked\n";
}
