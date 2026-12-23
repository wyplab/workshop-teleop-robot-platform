// sig_layout_demo.cpp — 第五章离线实验：两端信令报文布局对照
//
// 信令报文在仓库里有两份独立定义：
//   服务端 / 机器人端共用  ENET/SigServer/define.h
//   Windows 客户端         ECloudAssistant/UI/tool/defin.h
// 三端都是把结构体按字节直接发送，没有任何序列化层。只要两份定义在某个字段上
// 出现 1 字节偏差，对端就会按错误边界拆包。本程序对同一组报文打印
// "总长 + 每个字段的字节偏移 + 命令字与枚举的数值"，并给出一个汇总哈希。
//
// 同一份源码编译两遍：默认包含服务端头；加 -DEND_CLIENT 包含客户端头。
// 两次运行的 SUMMARY 相同，才说明两端对同一条报文的字节布局理解一致。
// 带 INFO 前缀的行是两端【不同】的事实，故意不计入哈希。
//
// 编译与运行命令见 05-信令拆包与重连.md 第 6 节。

#ifdef END_CLIENT
#include "../../ECloudAssistant/UI/tool/defin.h"
#else
#include "../../ENET/SigServer/define.h"
#include "../../ENET/SigServer/SimHandoff.h"   // 仅服务端 / 机器人端使用的 SimStopFrame
#endif

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

static unsigned long long g_hash = 1469598103934665603ull;   // FNV-1a

static std::string S(long long v) { return std::to_string(v); }

// 写一行并计入哈希
static void Emit(const std::string& line)
{
    std::printf("%s\n", line.c_str());
    for (unsigned char c : line)
    {
        g_hash ^= c;
        g_hash *= 1099511628211ull;
    }
}

#define SIZEOF(T) S(static_cast<long long>(sizeof(T)))
#define AT(T, f) S(static_cast<long long>(offsetof(T, f)))

// 两端命名不同的类型，用统一的别名书写同一张表
#ifdef END_CLIENT
#define KEY_T        Key_Body
#define WHEEL_T      Wheel_Body
#define MOUSEMOVE_T  MouseMove_Body
#define MOUSE_T      Mouse_Body
#define MOUSE_BTN    mouseButtons
#define HB_T         Heartbeat_Body
#define HBREPLY_T    HeartbeatReply_Body
#define VELOCITY_T   Velocity_Body
#define GIMBAL_T     Gimbal_Body
#define ESTOP_T      Estop_Body
#define ROBOTSTATE_T RobotState_Body
#define RECORD_T     RecordCtrl_Body
#define DEVLIST_T    DeviceList_Body
#else
#define KEY_T        Key_body
#define WHEEL_T      Wheel_body
#define MOUSEMOVE_T  MouseMove_body
#define MOUSE_T      Mouse_body
#define MOUSE_BTN    mouseType
#define HB_T         Heartbeat_body
#define HBREPLY_T    HeartbeatReply_body
#define VELOCITY_T   Velocity_body
#define GIMBAL_T     Gimbal_body
#define ESTOP_T      Estop_body
#define ROBOTSTATE_T RobotState_body
#define RECORD_T     RecordCtrl_body
#define DEVLIST_T    DeviceList_body
#endif

int main()
{
#ifdef END_CLIENT
    std::printf("END=client header=ECloudAssistant/UI/tool/defin.h\n");
#else
    std::printf("END=server header=ENET/SigServer/define.h\n");
#endif

    // ---- 包头与注册、建流 ----
    Emit("packet_head size=" + SIZEOF(packet_head) + " len@" + AT(packet_head, len) + " cmd@" + AT(packet_head, cmd));
    Emit("JOIN req size=" + SIZEOF(Join_body) + " id@" + AT(Join_body, id));
    Emit("JOIN reply size=" + SIZEOF(JoinReply_body) + " result@" + AT(JoinReply_body, result));
    Emit("OBTAINSTREAM req size=" + SIZEOF(ObtainStream_body) + " id@" + AT(ObtainStream_body, id));
    Emit("OBTAINSTREAM ack size=" + SIZEOF(ObtainStreamReply_body) + " result@" + AT(ObtainStreamReply_body, result));
    Emit("CREATESTREAM req size=" + SIZEOF(CreateStream_body) + " addr@" + AT(CreateStream_body, streamAddres));
    Emit("CREATESTREAM reply size=" + SIZEOF(CreateStreamReply_body) + " result@" + AT(CreateStreamReply_body, result) +
         " addr@" + AT(CreateStreamReply_body, streamAddres));
    Emit("PLAYSTREAM size=" + SIZEOF(PlayStream_body) + " result@" + AT(PlayStream_body, result) +
         " addr@" + AT(PlayStream_body, streamAddres));
    Emit("PLAYSTREAM short size=" + SIZEOF(PlayStreamReplay_body) + " result@" + AT(PlayStreamReplay_body, result));
    Emit("DELETESTREAM size=" + SIZEOF(DeleteStream_body) + " count@" + AT(DeleteStream_body, streamCount));

    // ---- 键鼠 ----
    Emit("KEY size=" + SIZEOF(KEY_T) + " type@" + AT(KEY_T, type) + " key@" + AT(KEY_T, key));
    Emit("WHEEL size=" + SIZEOF(WHEEL_T) + " wheel@" + AT(WHEEL_T, wheel));
    Emit("MOUSEMOVE size=" + SIZEOF(MOUSEMOVE_T) + " xl@" + AT(MOUSEMOVE_T, xl_ratio) + " xr@" + AT(MOUSEMOVE_T, xr_ratio) +
         " yl@" + AT(MOUSEMOVE_T, yl_ratio) + " yr@" + AT(MOUSEMOVE_T, yr_ratio));
    Emit("MOUSE size=" + SIZEOF(MOUSE_T) + " type@" + AT(MOUSE_T, type) + " buttons@" + AT(MOUSE_T, MOUSE_BTN));

    // ---- 心跳 ----
    Emit("HEARTBEAT size=" + SIZEOF(HB_T) + " ts@" + AT(HB_T, timestamp));
    Emit("HEARTBEAT reply size=" + SIZEOF(HBREPLY_T) + " ts@" + AT(HBREPLY_T, timestamp));

    // ---- 遥操作 ----
    Emit("VELOCITY size=" + SIZEOF(VELOCITY_T) + " seq@" + AT(VELOCITY_T, seq) + " ts@" + AT(VELOCITY_T, timestamp) +
         " linear@" + AT(VELOCITY_T, linear) + " angular@" + AT(VELOCITY_T, angular));
    Emit("GIMBAL size=" + SIZEOF(GIMBAL_T) + " seq@" + AT(GIMBAL_T, seq) + " ts@" + AT(GIMBAL_T, timestamp) +
         " pan@" + AT(GIMBAL_T, pan) + " tilt@" + AT(GIMBAL_T, tilt));
    Emit("ESTOP size=" + SIZEOF(ESTOP_T) + " reason@" + AT(ESTOP_T, reason) + " state@" + AT(ESTOP_T, state));
    Emit("ROBOTSTATE size=" + SIZEOF(ROBOTSTATE_T) + " last_seq@" + AT(ROBOTSTATE_T, last_seq) +
         " last_cmd_ts@" + AT(ROBOTSTATE_T, last_cmd_ts) + " cmd_age_ms@" + AT(ROBOTSTATE_T, cmd_age_ms) +
         " estop@" + AT(ROBOTSTATE_T, estop) + " reason@" + AT(ROBOTSTATE_T, reason) +
         " is_controller@" + AT(ROBOTSTATE_T, is_controller));
    Emit("RECORD_CTRL size=" + SIZEOF(RECORD_T) + " action@" + AT(RECORD_T, action) + " result@" + AT(RECORD_T, result) +
         " recording@" + AT(RECORD_T, recording) + " seq@" + AT(RECORD_T, seq) + " ts@" + AT(RECORD_T, timestamp) +
         " tag@" + AT(RECORD_T, tag) + " detail@" + AT(RECORD_T, detail));

    // ---- 设备列表 ----
    Emit("DEVICE_LIST size=" + SIZEOF(DEVLIST_T) + " count@" + AT(DEVLIST_T, count) + " devices@" + AT(DEVLIST_T, devices));

    // ---- 命令字与枚举的数值（直接写进包里的数）----
    Emit("cmd JOIN=" + S(JOIN) + " OBTAINSTREAM=" + S(OBTAINSTREAM) + " CREATESTREAM=" + S(CREATESTREAM) +
         " PLAYSTREAM=" + S(PLAYSTREAM) + " DELETESTREAM=" + S(DELETESTREAM));
    Emit("cmd MOUSE=" + S(MOUSE) + " MOUSEMOVE=" + S(MOUSEMOVE) + " KEY=" + S(KEY) + " WHEEL=" + S(WHEEL) +
         " HEARTBEAT=" + S(HEARTBEAT));
    Emit("cmd VELOCITY=" + S(VELOCITY) + " GIMBAL=" + S(GIMBAL) + " ESTOP=" + S(ESTOP) + " ROBOTSTATE=" + S(ROBOTSTATE) +
         " RECORD_CTRL=" + S(RECORD_CTRL) + " LIST_DEVICES=" + S(LIST_DEVICES));

    packet_head fresh;
#ifdef END_CLIENT
    const long long ok = S_OK_, err = SERVER_ERROR;
#else
    const long long ok = SUCCESSFUL, err = ERROR;
#endif
    Emit("result ok=" + S(ok) + " error=" + S(err) + " sizeof(ResultCode)=" + SIZEOF(ResultCode));
    Emit("estop RELEASED=" + S(ESTOP_RELEASED) + " TRIGGERED=" + S(ESTOP_TRIGGERED));
    Emit("estop reason NONE=" + S(ESTOP_NONE) + " OPERATOR=" + S(ESTOP_OPERATOR) + " CTRL_LOST=" + S(ESTOP_CTRL_LOST) +
         " TIMEOUT=" + S(ESTOP_TIMEOUT) + " VIDEO_LOST=" + S(ESTOP_VIDEO_LOST));
    Emit("record STOP=" + S(RECORD_STOP) + " START=" + S(RECORD_START) + " STATUS=" + S(RECORD_STATUS));

    // ---- 两端【不同】的事实：不计入哈希，只如实打印 ----
    std::printf("INFO packet_head default: len=%u cmd=%u\n", static_cast<unsigned>(fresh.len), static_cast<unsigned>(fresh.cmd));
#ifndef END_CLIENT
    std::printf("INFO server RoleState: IDLE=%d NONE=%d CLOSE=%d PULLER=%d PUSHER=%d (not sent on the wire)\n",
                static_cast<int>(IDLE), static_cast<int>(NONE), static_cast<int>(CLOSE),
                static_cast<int>(PULLER), static_cast<int>(PUSHER));
    std::printf("INFO SIM_STOP cmd=0x%x sizeof(SimStopFrame)=%u\n", static_cast<unsigned>(SIM_STOP),
                static_cast<unsigned>(sizeof(SimStopFrame)));
#else
    std::printf("INFO client header has no RoleState / SIM_STOP; client State lives in Net/SigConnection.h\n");
#endif

    std::printf("SUMMARY %016llx\n", g_hash);
    return 0;
}
