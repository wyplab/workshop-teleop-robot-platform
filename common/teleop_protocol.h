#ifndef TELEOP_PROTOCOL_H
#define TELEOP_PROTOCOL_H
//
// teleop_protocol.h —— 信令线上协议的单一来源（single source of truth）
//
// 使用方（三方共同编译本头文件）：
//   Windows 客户端    ECloudAssistant/（qmake + MSVC，/utf-8）
//   Linux 服务端      ENET/SigServer、ENET/LoginServer、ENET/LoadBanceServer（CMake + GCC，WSL）
//   机器人端          ENET/RobotSim（复用 ../SigServer/define.h 链入）
//
// 修改约定（线上契约）：
//   1. 结构体字段顺序即线上字节布局，#pragma pack(1)；只允许追加字段，不得调整既有字段顺序。
//   2. 枚举值是线上数值：改名必须保持取值不变；新增命令字从 LIST_DEVICES 之后顺延或显式指定。
//   3. static_assert 钉住关键命令字取值与结构体总长：任何一端编译不过即为布局漂移报警。
//   4. 两端字段命名以本文件为准（历史上客户端 _Body / 服务端 _body 的漂移已统一为 _body）。
//
#include <cstdint>
#include <array>
#include <string>
#include <cstring>
#include <algorithm>

// 需要 1 字节对齐，保证客户端 / 服务端 / 机器人端结构体布局完全一致
#pragma pack(push,1)

// 定长字符数组的安全拷贝：保证以 '\0' 结尾，避免 GetXxx 越界读。
// 刻意不用 std::min：本头会被包含 windows.h 的客户端编译单元引入，min/max 宏会破坏调用。
template <size_t N>
inline void CopyToFixed(std::array<char, N>& dst, const std::string& src)
{
    size_t n = (src.size() < N - 1) ? src.size() : (N - 1);
    if(n > 0)
    {
        std::memcpy(dst.data(), src.data(), n);
    }
    dst[n] = '\0';
}

// ---------------- cmd 命令字 ----------------
// 取值全部显式书写：新增命令字不再依赖隐式顺延，防止两端插入位置不一致导致错位。
enum Cmd : uint16_t
{
    // 0~4：登录链（LoadBanceServer / LoginServer）专用
    Monitor        = 0,   // LoginSvr -> LoadBanceSvr：负载上报（mem/ip/port）
    CMD_ERROR      = 1,   // 错误应答命令字；旧名 ERROR_（客户端）/ ERROR（服务端），
                          // 改名避开 windows.h 的 ERROR 宏，并与 ResultCode::SERVER_ERROR 区分
    Login          = 2,   // 登录请求（登录链）
    Register       = 3,   // 注册请求（登录链）
    Destroy        = 4,   // 注销（登录链）

    // 5~20：遥操作信令（SigServer）
    JOIN           = 5,   // 设备注册 / 创建房间
    OBTAINSTREAM   = 6,   // 拉流
    CREATESTREAM   = 7,   // 创建流
    PLAYSTREAM     = 8,   // 播放流
    DELETESTREAM   = 9,   // 删除流
    MOUSE          = 10,  // 鼠标事件
    MOUSEMOVE      = 11,  // 鼠标移动
    KEY            = 12,  // 键盘事件
    WHEEL          = 13,  // 滚轮事件
    HEARTBEAT      = 14,  // 心跳
    VELOCITY       = 15,  // 遥操作：线速度 / 角速度
    GIMBAL         = 16,  // 遥操作：云台角速度
    ESTOP          = 17,  // 遥操作：急停触发 / 解除
    ROBOTSTATE     = 18,  // 遥操作：机器人状态遥测回传
    RECORD_CTRL    = 19,  // 录像控制指令：启停远端录像与状态回执
    LIST_DEVICES   = 20,  // 查询在线设备列表（请求/应答复用命令字）

    SIM_STOP       = 0x5301, // SigSvr ↔ RobotSim：仅仿真停车确认
};

// ---------------- 应答结果码 ----------------
enum ResultCode
{
    SUCCESSFUL           = 0,  // 成功（旧名 S_OK_ / S_OK）
    SERVER_ERROR         = 1,  // 失败（旧名 ERROR_ / ERROR，见上）
    REQUEST_TIMEOUT      = 2,  // 请求超时
    ALREADY_REGISTERED   = 3,  // 已注册（旧拼写 ALREADY_REDISTERED）
    USER_DISAPPEAR       = 4,  // 用户不存在
    ALREADY_LOGIN        = 5,  // 已登录
    VERIFICATION_FAILED  = 6,  // 验证失败（旧拼写 VERFICATE_FAILED）
};

// ---------------- 包头 ----------------
struct packet_head
{
    packet_head() : len(0), cmd(0) {}
    uint16_t len;   // 整包长度（包头 + 包体）
    uint16_t cmd;   // 命令字
};

// ---------------- 登录链（客户端 ↔ LoadBanceSvr ↔ LoginSvr） ----------------
struct Login_Info : public packet_head
{
    Login_Info():packet_head()
    {
        cmd = Login;
        len = sizeof(Login_Info);
        timestamp = -1;
    }
    uint64_t timestamp;
};

// 登录应答（LoadBanceSvr -> 客户端：指定 LoginSvr 地址）
struct LoginReply : public packet_head
{
    LoginReply():packet_head()
    {
        cmd = Login;  //如果请求超时，将这个cmd置为CMD_ERROR
        len = sizeof(LoginReply);
        port = 0;
        ip.fill('\0');
    }
    std::string GetIp() const
    {
        return std::string(ip.data(), strnlen(ip.data(), ip.size()));
    }
    uint16_t port;
    std::array<char,16> ip;
};

struct UserRegister : public packet_head
{
    UserRegister():packet_head()
    {
        cmd = Register;
        len = sizeof(UserRegister);
        code.fill('\0');
        name.fill('\0');
        count.fill('\0');
        passwd.fill('\0');
        timestamp = 0;
    }
    void SetCode(const std::string& str)
    {
        CopyToFixed(code, str);
    }
    std::string GetCode() const
    {
        return std::string(code.data(), strnlen(code.data(), code.size()));
    }
    void SetName(const std::string& str)
    {
        CopyToFixed(name, str);
    }
    std::string GetName() const
    {
        return std::string(name.data(), strnlen(name.data(), name.size()));
    }
    void SetCount(const std::string& str)
    {
        CopyToFixed(count, str);
    }
    std::string GetCount() const
    {
        return std::string(count.data(), strnlen(count.data(), count.size()));
    }
    void SetPasswd(const std::string& str)
    {
        CopyToFixed(passwd, str);
    }
    std::string GetPasswd() const
    {
        return std::string(passwd.data(), strnlen(passwd.data(), passwd.size()));
    }
    std::array<char,20> code;
    std::array<char,20> name;
    std::array<char,12> count;
    std::array<char,20> passwd;
    uint64_t timestamp;
};

struct UserLogin : public packet_head
{
    UserLogin():packet_head()
    {
        cmd = Login;
        len = sizeof(UserLogin);
        code.fill('\0');
        count.fill('\0');
        passwd.fill('\0');
        timestamp = 0;
    }
    void SetCode(const std::string& str)
    {
        CopyToFixed(code, str);
    }
    std::string GetCode() const
    {
        return std::string(code.data(), strnlen(code.data(), code.size()));
    }
    void SetCount(const std::string& str)
    {
        CopyToFixed(count, str);
    }
    std::string GetCount() const
    {
        return std::string(count.data(), strnlen(count.data(), count.size()));
    }
    void SetPasswd(const std::string& str)
    {
        CopyToFixed(passwd, str);
    }
    std::string GetPasswd() const
    {
        return std::string(passwd.data(), strnlen(passwd.data(), passwd.size()));
    }
    std::array<char,20> code;
    std::array<char,12> count;
    std::array<char,33> passwd; //Md5
    uint64_t timestamp;
};

struct RegisterResult : public packet_head
{
    RegisterResult():packet_head()
    {
        cmd = Register;
        len = sizeof(RegisterResult);
        resultCode = SERVER_ERROR;
    }
    ResultCode resultCode;
};

// 登录结果（LoginSvr -> 客户端：携带 SigSvr 地址）
struct LoginResult : public packet_head
{
    LoginResult() : packet_head()
    {
        cmd = Login;
        len = sizeof(LoginResult);
        resultCode = SERVER_ERROR;
        port = 0;
        ctrSvrIp.fill('\0');
    }
    void SetIp(const std::string& str)
    {
        CopyToFixed(ctrSvrIp, str);
    }
    std::string GetIp() const
    {
        return std::string(ctrSvrIp.data(), strnlen(ctrSvrIp.data(), ctrSvrIp.size()));
    }
    ResultCode resultCode;
    uint16_t port;
    std::array<char, 16> ctrSvrIp;
};

struct UserDestroy : public packet_head
{
    UserDestroy(): packet_head()
    {
        cmd = Destroy;
        len = sizeof(UserDestroy);
        code.fill('\0');
    }
    void SetCode(const std::string& str) // 旧名 SeCode（拼写笔误）
    {
        CopyToFixed(code, str);
    }
    std::string GetCode() const
    {
        return std::string(code.data(), strnlen(code.data(), code.size()));
    }
    std::array<char,20> code;
};

// 负载上报（LoginSvr -> LoadBanceSvr，cmd=Monitor；LoadBanceSvr 按内存占用选最空闲节点）
struct Monitor_body : public packet_head {
    Monitor_body()
        :packet_head()
    {
        cmd = Monitor;
        len = sizeof(Monitor_body);
        mem = 0;
        ip.fill('\0');
        port = 0;
    }
    void SetIp(const std::string& str)
    {
        CopyToFixed(ip, str);
    }
    std::string GetIp() const
    {
        return std::string(ip.data(), strnlen(ip.data(), ip.size()));
    }
    uint8_t mem;   // 内存占用百分比，用于负载排序
    std::array<char, 16> ip;
    uint16_t port;
};

// ---------------- 遥操作信令（客户端 ↔ SigSvr ↔ 机器人端） ----------------
// 创建房间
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
        result = SERVER_ERROR;
    }

    void SetCode(const ResultCode code) { result = code; }
    ResultCode result;
};

// 拉流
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
        result = SERVER_ERROR;
    }

    void SetCode(const ResultCode code) { result = code; }
    ResultCode result;
};

// 创建流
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
        result = SERVER_ERROR;
        streamAddres.fill('\0');
    }

    void SetstreamAddres(const std::string& str) { CopyToFixed(streamAddres, str); }
    std::string GetstreamAddres() const { return std::string(streamAddres.data()); }
    void SetCode(const ResultCode code) { result = code; }

    ResultCode result;
    std::array<char, 70> streamAddres;
};

// 播放流
struct PlayStream_body : public packet_head
{
    PlayStream_body() : packet_head()
    {
        cmd = PLAYSTREAM;
        len = sizeof(PlayStream_body);
        result = SERVER_ERROR;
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
        result = SERVER_ERROR;
    }

    void SetCode(const ResultCode code) { result = code; }
    ResultCode result;
};

// 删除流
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
    RELEASE = 1, // 旧拼写 RELESE（仅服务端侧曾漂移）
};

// 注意：字段顺序必须两端一致（type 在前，key 在后）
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
        mouseButtons = NoButton;
    }

    MouseKeyType type;
    MouseType mouseButtons; // 旧名 mouseType（服务端侧）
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

// ---------------- 布局与取值哨兵 ----------------
// 任一端改动字段顺序 / 编译器打包行为变化 / 枚举取值被误改时，编译立即失败。
// 无固定底层类型的 enum（ResultCode）按 int 计入布局，若平台有异会被这里的总长断言捕获。
static_assert(sizeof(packet_head) == 4, "wire layout drift: packet_head");
static_assert(Cmd::JOIN == 5 && Cmd::SIM_STOP == 0x5301, "wire values drift: Cmd anchors");
static_assert(Cmd::LIST_DEVICES == 20, "wire values drift: Cmd tail");
static_assert(ResultCode::SUCCESSFUL == 0 && ResultCode::SERVER_ERROR == 1, "wire values drift: ResultCode");
static_assert(sizeof(Join_body) == 14, "wire layout drift: Join_body");
static_assert(sizeof(Key_body) == 7 && sizeof(Mouse_body) == 6, "wire layout drift: key/mouse");
static_assert(sizeof(Heartbeat_body) == 12, "wire layout drift: heartbeat");
static_assert(sizeof(Velocity_body) == 24 && sizeof(Gimbal_body) == 24, "wire layout drift: teleop cmd");
static_assert(sizeof(Estop_body) == 6, "wire layout drift: estop");
static_assert(sizeof(RobotState_body) == 40, "wire layout drift: robot state");
static_assert(sizeof(RecordCtrl_body) == 148, "wire layout drift: record ctrl");
static_assert(sizeof(DeviceList_body) == 262, "wire layout drift: device list");
static_assert(sizeof(Login_Info) == 12 && sizeof(LoginReply) == 22, "wire layout drift: login chain");
static_assert(sizeof(UserLogin) == 77 && sizeof(LoginResult) == 26, "wire layout drift: login chain");
static_assert(sizeof(UserDestroy) == 24 && sizeof(Monitor_body) == 23, "wire layout drift: login chain");

#endif // TELEOP_PROTOCOL_H
