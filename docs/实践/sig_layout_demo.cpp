// sig_layout_demo.cpp — 第五章离线实验：信令报文布局对照
//
// 信令报文的线上定义已统一到单一来源 common/teleop_protocol.h：
//   Windows 客户端 / ENET 三个服务端 / 机器人端编译同一份头文件。
// 三端都是把结构体按字节直接发送，没有任何序列化层。字段只要出现 1 字节偏差，
// 对端就会按错误边界拆包。本程序对同一组报文打印
// "总长 + 每个字段的字节偏移 + 命令字与枚举的数值"，并给出一个汇总哈希（布局指纹）。
//
// 历史说明：本实验最初用于比对客户端 defin.h 与服务端 define.h 两份手抄定义是否一致；
// 两份定义已于仓库整改时合并为 common/teleop_protocol.h，并由其中的 static_assert
// 在编译期钉住关键取值与总长。本程序保留为布局指纹与教学走查工具。
//
// 编译与运行命令见 05-信令拆包与重连.md 第 6 节。

#include "../../ENET/SigServer/define.h"   // 链入 common/teleop_protocol.h + RoleState/NowMillis
#include "../../ENET/SigServer/SimHandoff.h" // SimStopFrame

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

int main()
{
    std::printf("END=unified header=common/teleop_protocol.h\n");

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
    Emit("KEY size=" + SIZEOF(Key_body) + " type@" + AT(Key_body, type) + " key@" + AT(Key_body, key));
    Emit("WHEEL size=" + SIZEOF(Wheel_body) + " wheel@" + AT(Wheel_body, wheel));
    Emit("MOUSEMOVE size=" + SIZEOF(MouseMove_body) + " xl@" + AT(MouseMove_body, xl_ratio) + " xr@" + AT(MouseMove_body, xr_ratio) +
         " yl@" + AT(MouseMove_body, yl_ratio) + " yr@" + AT(MouseMove_body, yr_ratio));
    Emit("MOUSE size=" + SIZEOF(Mouse_body) + " type@" + AT(Mouse_body, type) + " buttons@" + AT(Mouse_body, mouseButtons));

    // ---- 心跳 ----
    Emit("HEARTBEAT size=" + SIZEOF(Heartbeat_body) + " ts@" + AT(Heartbeat_body, timestamp));
    Emit("HEARTBEAT reply size=" + SIZEOF(HeartbeatReply_body) + " ts@" + AT(HeartbeatReply_body, timestamp));

    // ---- 遥操作 ----
    Emit("VELOCITY size=" + SIZEOF(Velocity_body) + " seq@" + AT(Velocity_body, seq) + " ts@" + AT(Velocity_body, timestamp) +
         " linear@" + AT(Velocity_body, linear) + " angular@" + AT(Velocity_body, angular));
    Emit("GIMBAL size=" + SIZEOF(Gimbal_body) + " seq@" + AT(Gimbal_body, seq) + " ts@" + AT(Gimbal_body, timestamp) +
         " pan@" + AT(Gimbal_body, pan) + " tilt@" + AT(Gimbal_body, tilt));
    Emit("ESTOP size=" + SIZEOF(Estop_body) + " reason@" + AT(Estop_body, reason) + " state@" + AT(Estop_body, state));
    Emit("ROBOTSTATE size=" + SIZEOF(RobotState_body) + " last_seq@" + AT(RobotState_body, last_seq) +
         " last_cmd_ts@" + AT(RobotState_body, last_cmd_ts) + " cmd_age_ms@" + AT(RobotState_body, cmd_age_ms) +
         " estop@" + AT(RobotState_body, estop) + " reason@" + AT(RobotState_body, reason) +
         " is_controller@" + AT(RobotState_body, is_controller));
    Emit("RECORD_CTRL size=" + SIZEOF(RecordCtrl_body) + " action@" + AT(RecordCtrl_body, action) + " result@" + AT(RecordCtrl_body, result) +
         " recording@" + AT(RecordCtrl_body, recording) + " seq@" + AT(RecordCtrl_body, seq) + " ts@" + AT(RecordCtrl_body, timestamp) +
         " tag@" + AT(RecordCtrl_body, tag) + " detail@" + AT(RecordCtrl_body, detail));

    // ---- 设备列表 ----
    Emit("DEVICE_LIST size=" + SIZEOF(DeviceList_body) + " count@" + AT(DeviceList_body, count) + " devices@" + AT(DeviceList_body, devices));

    // ---- 登录链（客户端 ↔ LoadBanceSvr ↔ LoginSvr） ----
    Emit("LOGIN_INFO size=" + SIZEOF(Login_Info) + " ts@" + AT(Login_Info, timestamp));
    Emit("LOGIN_REPLY size=" + SIZEOF(LoginReply) + " port@" + AT(LoginReply, port) + " ip@" + AT(LoginReply, ip));
    Emit("USER_LOGIN size=" + SIZEOF(UserLogin) + " passwd@" + AT(UserLogin, passwd));
    Emit("LOGIN_RESULT size=" + SIZEOF(LoginResult) + " resultCode@" + AT(LoginResult, resultCode) +
         " port@" + AT(LoginResult, port) + " ip@" + AT(LoginResult, ctrSvrIp));
    Emit("MONITOR size=" + SIZEOF(Monitor_body) + " mem@" + AT(Monitor_body, mem) + " ip@" + AT(Monitor_body, ip) +
         " port@" + AT(Monitor_body, port));

    // ---- 命令字与枚举的数值（直接写进包里的数）----
    Emit("cmd JOIN=" + S(JOIN) + " OBTAINSTREAM=" + S(OBTAINSTREAM) + " CREATESTREAM=" + S(CREATESTREAM) +
         " PLAYSTREAM=" + S(PLAYSTREAM) + " DELETESTREAM=" + S(DELETESTREAM));
    Emit("cmd MOUSE=" + S(MOUSE) + " MOUSEMOVE=" + S(MOUSEMOVE) + " KEY=" + S(KEY) + " WHEEL=" + S(WHEEL) +
         " HEARTBEAT=" + S(HEARTBEAT));
    Emit("cmd VELOCITY=" + S(VELOCITY) + " GIMBAL=" + S(GIMBAL) + " ESTOP=" + S(ESTOP) + " ROBOTSTATE=" + S(ROBOTSTATE) +
         " RECORD_CTRL=" + S(RECORD_CTRL) + " LIST_DEVICES=" + S(LIST_DEVICES));
    Emit("cmd Monitor=" + S(Monitor) + " Login=" + S(Login) + " Register=" + S(Register) + " Destroy=" + S(Destroy) +
         " SIM_STOP=0x" + S(SIM_STOP));

    packet_head fresh;
    const long long ok = SUCCESSFUL, err = SERVER_ERROR;
    Emit("result ok=" + S(ok) + " error=" + S(err) + " sizeof(ResultCode)=" + SIZEOF(ResultCode));
    Emit("estop RELEASED=" + S(ESTOP_RELEASED) + " TRIGGERED=" + S(ESTOP_TRIGGERED));
    Emit("estop reason NONE=" + S(ESTOP_NONE) + " OPERATOR=" + S(ESTOP_OPERATOR) + " CTRL_LOST=" + S(ESTOP_CTRL_LOST) +
         " TIMEOUT=" + S(ESTOP_TIMEOUT) + " VIDEO_LOST=" + S(ESTOP_VIDEO_LOST));
    Emit("record STOP=" + S(RECORD_STOP) + " START=" + S(RECORD_START) + " STATUS=" + S(RECORD_STATUS));

    // ---- 编译器相关、不计入哈希的事实 ----
    std::printf("INFO packet_head default: len=%u cmd=%u\n", static_cast<unsigned>(fresh.len), static_cast<unsigned>(fresh.cmd));
    std::printf("INFO server RoleState: IDLE=%d NONE=%d CLOSE=%d PULLER=%d PUSHER=%d (not sent on the wire)\n",
                static_cast<int>(IDLE), static_cast<int>(NONE), static_cast<int>(CLOSE),
                static_cast<int>(PULLER), static_cast<int>(PUSHER));
    std::printf("INFO sizeof(SimStopFrame)=%u\n", static_cast<unsigned>(sizeof(SimStopFrame)));

    std::printf("SUMMARY %016llx\n", g_hash);
    return 0;
}
