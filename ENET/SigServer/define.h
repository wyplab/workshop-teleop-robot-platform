#ifndef _SIG_DEFINE_H_
#define _SIG_DEFINE_H_
//
// SigServer 侧协议入口：线上包结构统一由 common/teleop_protocol.h 定义（单一来源），
// 本文件只保留 SigServer 特有的内容，供既有 include 路径（含 ENET/tests、RobotSim、docs 实践脚本）兼容。
// 编译期由 ENET 顶层 CMakeLists 的 include_directories(${CMAKE_SOURCE_DIR}/../common) 提供 -I 搜索路径。
//
#include <cstdint>
#include <chrono>
#include "../../common/teleop_protocol.h"

// 单调时钟毫秒，用于心跳与超时判定（不受系统时间调整影响）
inline int64_t NowMillis()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// 客户端角色状态
enum RoleState
{
    IDLE,   // 已注册，未拉流也未推流
    NONE,   // 未注册
    CLOSE,  // 已断开
    PULLER, // 拉流端（控制端）
    PUSHER, // 推流端（被控端）
};

#endif
