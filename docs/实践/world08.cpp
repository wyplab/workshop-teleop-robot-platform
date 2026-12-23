// Chapter 08: exercise the current SimRobot and WorkshopWorld without ROS or video.
#include "ENET/RobotSim/SimRobot.h"
#include <cmath>
#include <iomanip>
#include <iostream>
#define TEST(x) do { if (!(x)) { std::cerr << "FAIL " << __LINE__ << " " << #x << '\n'; return 1; } } while (0)
static bool closeTo(float a, float b) { return std::fabs(a-b)<1e-5f; }

int main() {
    std::cout << std::fixed << std::setprecision(6);
    SimRobot free;
    auto tick = [&](float dt, bool latched) {
        free.Step(dt,.4f,.5f,10,-5,latched,latched ? 1 : 0);
    };
    tick(0,false); tick(.51f,false);
    TEST(free.GetSnapshot().step==0);
    tick(.02f,false);
    auto s=free.GetSnapshot();
    TEST(closeTo(s.linear,.07f) && closeTo(s.angular,.12f) && closeTo(s.yaw,.0024f));
    TEST(closeTo(s.x,.0014f*std::cos(.0024f)) && closeTo(s.y,.0014f*std::sin(.0024f)));
    TEST(closeTo(s.pan_deg,.2f) && closeTo(s.tilt_deg,-.1f));
    std::cout << "step1 x="<<s.x<<" y="<<s.y<<" yaw="<<s.yaw<<" pan="<<s.pan_deg<<"\n";
    for(int i=1;i<5;i++) tick(.02f,false);
    s=free.GetSnapshot();
    std::cout << "step5 x="<<s.x<<" y="<<s.y<<" yaw="<<s.yaw<<" v="<<s.linear<<" w="<<s.angular<<"\n";
    TEST(closeTo(s.linear,.35f) && closeTo(s.angular,.5f) && closeTo(s.yaw,.034f));
    tick(.02f,true);
    auto halt=free.GetSnapshot();
    TEST(halt.step==6 && halt.linear==0 && halt.angular==0 && halt.pan_deg==s.pan_deg && halt.x==s.x);
    for(int i=0;i<700;i++) tick(.02f,false);
    TEST(free.GetSnapshot().pan_deg==120 && free.GetSnapshot().tilt_deg==-45);

    auto world=std::make_shared<WorkshopWorld>();
    auto p=world->GetSpawnPose("robot01");
    auto hit=world->CastWallRay(p.x,p.y,-1,0,12);
    TEST(hit.hit && closeTo(hit.dist,.95f));
    float gap=world->MeasureForwardClearance(p.x,p.y,3.14159265f);
    std::cout<<"rear wall="<<hit.dist<<" gap="<<gap<<"\n";
    TEST(closeTo(gap,.59f));
    for(int dir : {1,-1}) {
        SimRobot car(world,"robot01");
        bool slow=false, done=false;
        for(int i=1;i<=3000;i++) {
            car.Step(.02f,dir*.8f,0,0,0,false,0);
            auto r=car.GetSnapshot();
            if (r.obstacle_limited && r.linear!=0) slow=true;
            if (!r.obstacle_stopped) continue;
            TEST(slow && !r.estop && r.linear==0 && std::fabs(r.obstacle_clearance-.15f)<.006f);
            std::cout<<"dir="<<dir<<" step="<<i<<" gap="<<r.obstacle_clearance<<" x="<<r.x<<"\n";
            car.Step(.02f,-dir*.8f,0,0,0,false,0);
            TEST(car.GetSnapshot().linear*dir<0);
            done=true;
            break;
        }
        TEST(done);
    }
    std::cout<<"WORLD08 PASS\n";
}
