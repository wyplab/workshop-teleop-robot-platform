#include "RtmpPublisher.h"
#include "../RobotSim/SimRobot.h"
#include <cmath>
#include <iostream>

static bool parameters() {
    auto pub = RtmpPublisher::Create(nullptr);
    MediaInfo info{};
    info.video_codec_id = RTMP_CODEC_ID_H264;
    const uint8_t mixed[] = {0,0,0,1,0x67,0x42,0,30,0,0,1,0x68,0xce};
    const uint8_t avcc[] = {1,0x42,0,30,255,225,0,4,0x67,0x42,0,30,1,0,2,0x68,0xce};
    return pub->SetVideoParameterSets(mixed, sizeof mixed, info)
        && pub->SetVideoParameterSets(avcc, sizeof avcc, info)
        && !pub->SetVideoParameterSets(avcc, sizeof avcc - 1, info)
        && !pub->SetVideoParameterSets(mixed, 8, info);
}

static bool approach(float direction) {
    SimRobot robot(std::make_shared<WorkshopWorld>(), "robot01");
    bool limited = false;
    for (unsigned i = 1; i <= 3000; ++i) {
        robot.Step(.02f, direction * .8f, 0, 0, 0, false, 0);
        auto state = robot.GetSnapshot();
        if (state.step != i) return false;
        if (state.obstacle_limited && std::abs(state.linear) > 0) limited = true;
        if (!state.obstacle_stopped) continue;
        std::cout << direction << " clearance=" << state.obstacle_clearance << std::endl;
        if (!limited || state.linear != 0 || std::abs(state.obstacle_clearance - .15f) > .006f)
            return false;
        robot.Step(.02f, -direction * .8f, 0, 0, 0, false, 0);
        return robot.GetSnapshot().linear * direction < 0;
    }
    return false;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    if (std::string(argv[1]) == "publisher") return parameters() ? 0 : 1;
    return approach(1) && approach(-1) ? 0 : 1;
}
