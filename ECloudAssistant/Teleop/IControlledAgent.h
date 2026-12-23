#ifndef ICONTROLLEDAGENT_H
#define ICONTROLLEDAGENT_H

#include <cstdint>

// 被控端遥操作接收接口（桌面键鼠注入 vs 机器人运动控制解耦缝）
class IControlledAgent
{
public:
    virtual ~IControlledAgent() = default;

    virtual void OnVelocity(uint32_t seq, uint64_t timestamp, float linear, float angular) = 0;
    virtual void OnGimbal(uint32_t seq, uint64_t timestamp, float panRate, float tiltRate) = 0;
    virtual void OnEstop(uint8_t state, uint8_t reason) = 0;
};

#endif // ICONTROLLEDAGENT_H
