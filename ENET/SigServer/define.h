#ifndef _SIG_DEFINE_H_
#define _SIG_DEFINE_H_
#include <cstdint>
#include <array>
#include <string>
#include <cstring>
#include <algorithm>
#include <chrono>

// 单调时钟毫秒，用于心跳与超时判定（不受系统时间调整影响）
inline int64_t NowMillis()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// 需要 1 字节对齐，保证客户端 / 服务端 / 机器人端结构体布局完全一致
#pragma pack(push,1)

// 定长字符数组的安全拷贝：保证以 '\0' 结尾，避免 GetXxx 越界读
template <size_t N>
inline void CopyToFixed(std::array<char, N>& dst, const std::string& src)
{
    size_t n = std::min(src.size(), N - 1);
    if(n > 0)
    {
        std::memcpy(dst.data(), src.data(), n);
    }
    dst[n] = '\0';
}

// cmd 命令字
enum Cmd : uint16_t
{
    JOIN = 5,       // 设备注册 / 创建房间
    OBTAINSTREAM,   // 拉流
    CREATESTREAM,   // 创建流
    PLAYSTREAM,     // 播放流
    DELETESTREAM,   // 删除流
    MOUSE,          // 鼠标事件
    MOUSEMOVE,      // 鼠标移动
    KEY,            // 键盘事件
    WHEEL,          // 滚轮事件
    HEARTBEAT,      // 心跳
    VELOCITY,       // 遥操作：线速度 / 角速度
    GIMBAL,         // 遥操作：云台角速度
    ESTOP,          // 遥操作：急停触发 / 解除
    ROBOTSTATE,     // 遥操作：机器人状态遥测回传
    RECORD_CTRL,    // 录像控制指令：启停远端录像与状态回执
    LIST_DEVICES,   // 查询在线设备列表（请求/应答复用命令字）
    SIM_STOP = 0x5301, // SigSvr ↔ RobotSim：仅仿真停车确认
};

// 应答结果码
enum ResultCode
{
    SUCCESSFUL,         // 成功
    ERROR,              // 失败
    REQUEST_TIMEOUT,    // 请求超时
    ALREADY_REDISTERED, // 已注册
    USER_DISAPPEAR,     // 用户不存在
    ALREADY_LOGIN,      // 已登录
    VERFICATE_FAILED,   // 验证失败
};

// 客户端角色状态
enum RoleState
{
    IDLE,   // 已注册，未拉流也未推流
    NONE,   // 未注册
    CLOSE,  // 已断开
    PULLER, // 拉流端（控制端）
    PUSHER, // 推流端（被控端）
};

struct packet_head
{
    packet_head() : len(0), cmd(0) {}
    uint16_t len;   // 整包长度（包头 + 包体）
    uint16_t cmd;   // 命令字
};

// ---------------- 注册 ----------------
struct Join_body : public packet_head
{
    Join_body() : packet_head()
    {
        cmd = JOIN;
        len = sizeof(Join_body);
        id.fill('\0');
    }

    void SetId(const std::string& str) { CopyToFixed(id, str); }
    std::string GetId() const { return std::string(id.data()); }

    std::array<char, 10> id;
};

struct JoinReply_body : public packet_head
{
    JoinReply_body() : packet_head()
    {
        cmd = JOIN;
        len = sizeof(JoinReply_body);
        result = ERROR;
    }

    void SetCode(const ResultCode code) { result = code; }
    ResultCode result;
};

// ---------------- 拉流 ----------------
struct ObtainStream_body : public packet_head
{
    ObtainStream_body() : packet_head()
    {
        cmd = OBTAINSTREAM;
        len = sizeof(ObtainStream_body);
        id.fill('\0');
    }

    void SetId(const std::string& str) { CopyToFixed(id, str); }
    std::string GetId() const { return std::string(id.data()); }

    std::array<char, 10> id;
};

struct ObtainStreamReply_body : public packet_head
{
    ObtainStreamReply_body() : packet_head()
    {
        cmd = OBTAINSTREAM;
        len = sizeof(ObtainStreamReply_body);
        result = ERROR;
    }

    void SetCode(const ResultCode code) { result = code; }
    ResultCode result;
};

// ---------------- 创建流 ----------------
struct CreateStream_body : public packet_head
{
    CreateStream_body() : packet_head()
    {
        cmd = CREATESTREAM;
        len = sizeof(CreateStream_body);
        streamAddres.fill('\0');
    }

    void SetstreamAddres(const std::string& str) { CopyToFixed(streamAddres, str); }
    std::string GetstreamAddres() const { return std::string(streamAddres.data()); }

    // 服务端可下发建议推流地址；为空时由被控端自行拼接
    std::array<char, 70> streamAddres;
};

struct CreateStreamReply_body : public packet_head
{
    CreateStreamReply_body() : packet_head()
    {
        cmd = CREATESTREAM;
        len = sizeof(CreateStreamReply_body);
        result = ERROR;
        streamAddres.fill('\0');
    }

    void SetstreamAddres(const std::string& str) { CopyToFixed(streamAddres, str); }
    std::string GetstreamAddres() const { return std::string(streamAddres.data()); }
    void SetCode(const ResultCode code) { result = code; }

    ResultCode result;
    std::array<char, 70> streamAddres;
};

// ---------------- 播放流 ----------------
struct PlayStream_body : public packet_head
{
    PlayStream_body() : packet_head()
    {
        cmd = PLAYSTREAM;
        len = sizeof(PlayStream_body);
        result = ERROR;
        streamAddres.fill('\0');
    }

    void SetstreamAddres(const std::string& str) { CopyToFixed(streamAddres, str); }
    std::string GetstreamAddres() const { return std::string(streamAddres.data()); }
    void SetCode(const ResultCode code) { result = code; }

    ResultCode result;
    std::array<char, 70> streamAddres;
};

struct PlayStreamReplay_body : public packet_head
{
    PlayStreamReplay_body() : packet_head()
    {
        cmd = PLAYSTREAM;
        len = sizeof(PlayStreamReplay_body);
        result = ERROR;
    }

    void SetCode(const ResultCode code) { result = code; }
    ResultCode result;
};

// ---------------- 删除流 ----------------
struct DeleteStream_body : public packet_head
{
    DeleteStream_body() : packet_head()
    {
        cmd = DELETESTREAM;
        streamCount = -1;
        len = sizeof(DeleteStream_body);
    }

    void SetStreamCount(const int count) { streamCount = count; }

    // 剩余拉流端数量：为 0 时通知被控端可以停止推流
    int streamCount;
};

// ---------------- 键鼠 ----------------
enum MouseType : uint8_t
{
    NoButton     = 0,
    LeftButton   = 1,
    RightButton  = 2,
    MiddleButton = 4,
    XButton1     = 8,
    XButton2     = 16,
};

enum MouseKeyType : uint8_t
{
    PRESS  = 0,
    RELESE = 1,
};

// 注意：字段顺序必须与客户端 Key_Body 完全一致（type 在前，key 在后）
struct Key_body : public packet_head
{
    Key_body() : packet_head()
    {
        cmd = KEY;
        len = sizeof(Key_body);
        type = PRESS;
        key = 0;
    }

    MouseKeyType type;
    uint16_t key;
};

struct Wheel_body : public packet_head
{
    Wheel_body() : packet_head()
    {
        cmd = WHEEL;
        len = sizeof(Wheel_body);
        wheel = 0;
    }

    int8_t wheel;
};

struct MouseMove_body : public packet_head
{
    MouseMove_body() : packet_head()
    {
        cmd = MOUSEMOVE;
        len = sizeof(MouseMove_body);
        xl_ratio = xr_ratio = yl_ratio = yr_ratio = 0;
    }

    uint8_t xl_ratio;
    uint8_t xr_ratio;
    uint8_t yl_ratio;
    uint8_t yr_ratio;
};

struct Mouse_body : public packet_head
{
    Mouse_body() : packet_head()
    {
        cmd = MOUSE;
        len = sizeof(Mouse_body);
        type = PRESS;
        mouseType = NoButton;
    }

    MouseKeyType type;
    MouseType mouseType;
};

// ---------------- 心跳 ----------------
struct Heartbeat_body : public packet_head
{
    Heartbeat_body() : packet_head()
    {
        cmd = HEARTBEAT;
        len = sizeof(Heartbeat_body);
        timestamp = 0;
    }

    uint64_t timestamp;
};

struct HeartbeatReply_body : public packet_head
{
    HeartbeatReply_body() : packet_head()
    {
        cmd = HEARTBEAT;
        len = sizeof(HeartbeatReply_body);
        timestamp = 0;
    }

    uint64_t timestamp;
};

// ---------------- 遥操作指令 ----------------
// 控制端 -> 服务端 -> 被控端；按固定频率（50Hz）发送，带序号与时间戳，最新生效
struct Velocity_body : public packet_head
{
    Velocity_body() : packet_head()
    {
        cmd = VELOCITY;
        len = sizeof(Velocity_body);
        seq = 0;
        timestamp = 0;
        linear = 0.0f;
        angular = 0.0f;
    }

    uint32_t seq;
    uint64_t timestamp;  // 控制端发送时刻（单调时钟 ms）
    float linear;        // 线速度 m/s（前正后负）
    float angular;       // 角速度 rad/s（左转正右转负）
};

struct Gimbal_body : public packet_head
{
    Gimbal_body() : packet_head()
    {
        cmd = GIMBAL;
        len = sizeof(Gimbal_body);
        seq = 0;
        timestamp = 0;
        pan = 0.0f;
        tilt = 0.0f;
    }

    uint32_t seq;
    uint64_t timestamp;  // 控制端发送时刻（单调时钟 ms）
    float pan;           // 水平角速度 deg/s（向左正向右负）
    float tilt;          // 俯仰角速度 deg/s（向上正向下负）
};

enum EstopReason : uint8_t
{
    ESTOP_NONE       = 0,
    ESTOP_OPERATOR   = 1, // 操作员主动触发 / 解除
    ESTOP_CTRL_LOST  = 2, // 控制端断线（服务端注入）
    ESTOP_TIMEOUT    = 3, // 指令超时（服务端或机器人看门狗触发）
    ESTOP_VIDEO_LOST = 4, // 视频断流（推流中断或拉流超时触发）
};

enum EstopState : uint8_t
{
    ESTOP_RELEASED  = 0, // 解除急停
    ESTOP_TRIGGERED = 1, // 触发急停（锁存，需显式解除）
};

// 急停指令：不走 seq 去重，到达即生效
struct Estop_body : public packet_head
{
    Estop_body() : packet_head()
    {
        cmd = ESTOP;
        len = sizeof(Estop_body);
        reason = ESTOP_OPERATOR;
        state = ESTOP_TRIGGERED;
    }

    uint8_t reason;      // EstopReason
    uint8_t state;       // EstopState
};

// 机器人状态遥测：被控端 -> 服务端 -> 拉流端（10Hz）
struct RobotState_body : public packet_head
{
    RobotState_body() : packet_head()
    {
        cmd = ROBOTSTATE;
        len = sizeof(RobotState_body);
        last_seq = 0;
        last_cmd_ts = 0;
        cmd_age_ms = 0;
        estop = ESTOP_RELEASED;
        reason = ESTOP_NONE;
        is_controller = 0;
        reserved = 0;
        linear = 0.0f;
        angular = 0.0f;
        pan = 0.0f;
        tilt = 0.0f;
    }

    uint32_t last_seq;       // 机器人最近执行到的控制序号
    uint64_t last_cmd_ts;    // 对应指令发送时间戳（控制端单调时钟 ms，用于算 RTT）
    uint32_t cmd_age_ms;     // 机器人从收到该指令到发出本遥测包的停留时长（ms）
    uint8_t  estop;          // EstopState: 0=正常, 1=急停锁存
    uint8_t  reason;         // EstopReason
    uint8_t  is_controller;  // 服务端按接收方改写：1=当前持控制权, 0=观察模式
    uint8_t  reserved;
    float    linear;         // 实际线速度 m/s
    float    angular;        // 实际角速度 rad/s
    float    pan;            // 实际云台水平角 deg
    float    tilt;           // 实际云台俯仰角 deg
};

enum RecordAction : uint8_t
{
    RECORD_STOP   = 0, // 停止远端录像
    RECORD_START  = 1, // 启动远端录像
    RECORD_STATUS = 2, // 远端录像状态回执
};

// 录像控制与状态回执：控制端 -> 服务端 -> 被控端（反向回执状态）
struct RecordCtrl_body : public packet_head
{
    RecordCtrl_body() : packet_head()
    {
        cmd = RECORD_CTRL;
        len = sizeof(RecordCtrl_body);
        action = RECORD_STATUS;
        result = 0;
        recording = 0;
        reserved = 0;
        seq = 0;
        timestamp = 0;
        tag.fill('\0');
        detail.fill('\0');
    }

    void SetTag(const std::string& s) { CopyToFixed(tag, s); }
    std::string GetTag() const { return std::string(tag.data()); }
    void SetDetail(const std::string& s) { CopyToFixed(detail, s); }
    std::string GetDetail() const { return std::string(detail.data()); }

    uint8_t  action;         // RecordAction
    uint8_t  result;         // 0=成功, 非0=失败
    uint8_t  recording;      // 0=未录像, 1=正在录像
    uint8_t  reserved;
    uint32_t seq;
    uint64_t timestamp;
    std::array<char, 64> tag;
    std::array<char, 64> detail;
};

// 在线设备列表查询/应答：客户端发空包请求，服务端返回逗号分隔的在线可控制设备码
struct DeviceList_body : public packet_head
{
    DeviceList_body() : packet_head()
    {
        cmd = LIST_DEVICES;
        len = sizeof(DeviceList_body);
        count = 0;
        devices.fill('\0');
    }

    void SetDevices(const std::string& s) { CopyToFixed(devices, s); }
    std::string GetDevices() const { return std::string(devices.data(), strnlen(devices.data(), devices.size())); }

    uint16_t count;
    std::array<char, 256> devices;
};

#pragma pack(pop)
#endif
