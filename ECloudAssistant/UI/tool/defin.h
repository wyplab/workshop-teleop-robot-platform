#ifndef DEFIN_H
#define DEFIN_H
#include <cstdint>
#include <string>
#include <array>
#include <cstring>

#pragma pack(push,1)

// 定长字符数组安全拷贝：保证 '\0' 结尾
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

enum Cmd : uint16_t
{
    Minotor,
    ERROR_,
    Login,
    Register,
    Destory,
    JOIN,
    OBTAINSTREAM,
    CREATESTREAM,
    PLAYSTREAM,
    DELETESTREAM,
    MOUSE,
    MOUSEMOVE,
    KEY,
    WHEEL,
    HEARTBEAT,
    VELOCITY,
    GIMBAL,
    ESTOP,
    ROBOTSTATE,
    RECORD_CTRL,
    LIST_DEVICES,
};

enum ResultCode
{
    S_OK_ = 0,
    SERVER_ERROR ,
    REQUEST_TIMEOUT ,
    ALREADY_REDISTERED ,
    USER_DISAPPEAR,
    ALREADY_LOGIN,
    VERFICATE_FAILED,
};

struct packet_head {
    packet_head()
        :len(-1)
        , cmd(-1) {}
    uint16_t len;
    uint16_t cmd;
};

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

//登录应答
struct LoginReply : public packet_head
{
    LoginReply():packet_head()
    {
        cmd = Login;  //如果请求超时，将这个cmd置为ERROR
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

struct UserDestory : public packet_head
{
    UserDestory(): packet_head()
    {
        cmd = Destory;
        len = sizeof(UserDestory);
        code.fill('\0');
    }
    void SeCode(const std::string& str)
    {
        CopyToFixed(code, str);
    }
    std::string GetCode() const
    {
        return std::string(code.data(), strnlen(code.data(), code.size()));
    }
    std::array<char,20> code;
};

struct Monitor_body : public packet_head {
    Monitor_body()
        :packet_head()
    {
        cmd = Minotor;
        len = sizeof(Monitor_body);
        ip.fill('\0');
    }
    void SetIp(const std::string& str)
    {
        str.copy(ip.data(), ip.size(), 0);
    }
    std::string GetIp()
    {
        return std::string(ip.data());
    }
    uint8_t mem;
    std::array<char, 16> ip;
    uint16_t port;
};

//创建房间
struct Join_body : public packet_head
{
    Join_body() : packet_head()
    {
        cmd = JOIN;
        len = sizeof(Join_body);
        id.fill('\0');
    }
    void SetId(const std::string& str)
    {
        CopyToFixed(id, str);
    }
    std::string GetId() const
    {
        return std::string(id.data());
    }
    std::array<char,10> id;
};
//创建房间应答
struct JoinReply_body : public packet_head
{
    JoinReply_body() : packet_head()
    {
        cmd = JOIN;
        len = sizeof(JoinReply_body);
        result = SERVER_ERROR;
    }
    //设置结果
    void SetCode(const ResultCode code)
    {
        result = code;
    }
    ResultCode result;
};
//获取流
struct ObtainStream_body : public packet_head
{
    ObtainStream_body() : packet_head()
    {
        cmd = OBTAINSTREAM;
        len = sizeof(ObtainStream_body);
        id.fill('\0');
    }
    void SetId(const std::string& str)
    {
        CopyToFixed(id, str);
    }
    std::string GetId() const
    {
        return std::string(id.data());
    }
    std::array<char,10> id;
};
//获取流应答
struct ObtainStreamReply_body : public packet_head
{
    ObtainStreamReply_body() : packet_head()
    {
        cmd = OBTAINSTREAM;
        len = sizeof(ObtainStreamReply_body);
        result = SERVER_ERROR;
    }
    void SetCode(const ResultCode code)
    {
        result = code;
    }
    ResultCode result;
};
//创建流
struct CreateStream_body : public packet_head
{
    CreateStream_body() : packet_head()
    {
        cmd = CREATESTREAM;
        len = sizeof(CreateStream_body);
        streamAddres.fill('\0');
    }
    void SetstreamAddres(const std::string& str)
    {
        CopyToFixed(streamAddres, str);
    }
    std::string GetstreamAddres() const
    {
        return std::string(streamAddres.data());
    }
    // 服务端可下发建议推流地址；为空时由被控端自行拼接
    std::array<char,70> streamAddres;
};
//创建流应答 流地址和结果
struct CreateStreamReply_body : public packet_head
{
    CreateStreamReply_body() : packet_head()
    {
        cmd = CREATESTREAM;
        len = sizeof(CreateStreamReply_body);
        result = SERVER_ERROR;
        streamAddres.fill('\0');
    }
    void SetstreamAddres(const std::string& str)
    {
        // str.copy 不会补 '\0'，写满时下面的 std::string(data()) 会越界读
        CopyToFixed(streamAddres, str);
    }
    std::string GetstreamAddres() const
    {
        return std::string(streamAddres.data());
    }
    void SetCode(const ResultCode code)
    {
        result = code;
    }
    ResultCode result;
    std::array<char,70> streamAddres;
};

//播放流 提供播放流地址
struct PlayStream_body : public packet_head
{
    PlayStream_body() : packet_head()
    {
        cmd = PLAYSTREAM;
        len = sizeof(PlayStream_body);
        result = SERVER_ERROR;
        streamAddres.fill('\0');
    }
    void SetstreamAddres(const std::string& str)
    {
        // str.copy 不会补 '\0'，写满时下面的 std::string(data()) 会越界读
        CopyToFixed(streamAddres, str);
    }
    std::string GetstreamAddres() const
    {
        return std::string(streamAddres.data());
    }
    void SetCode(const ResultCode code)
    {
        result = code;
    }
    ResultCode result;
    std::array<char,70> streamAddres;
};

struct PlayStreamReplay_body : public packet_head
{
    PlayStreamReplay_body() : packet_head()
    {
        cmd = PLAYSTREAM;
        len = sizeof(PlayStreamReplay_body);
        result = SERVER_ERROR;
    }
    void SetCode(const ResultCode code)
    {
        result = code;
    }
    ResultCode result;
};

struct DeleteStream_body : public packet_head
{
    DeleteStream_body():packet_head()
    {
        cmd = DELETESTREAM;
        streamCount = -1;
        len = sizeof(DeleteStream_body);
    }
    void SetStreamCount(const int count)
    {
        streamCount = count;
    }
    int streamCount;//推流的时候，如果发现拉流数量为0,我们就需要停止推流，如果流数量不为0，就说明还有客户端连接，不能停止推流
};

enum MouseType : uint8_t
{
    NoButton         = 0,
    LeftButton       = 1,
    RightButton      = 2,
    MiddleButton     = 4,
    XButton1         = 8,
    XButton2         = 16,
};

enum MouseKeyType : uint8_t
{
    PRESS,
    RELEASE
};

struct Key_Body : public packet_head
{
    Key_Body()
        :packet_head()
    {
        cmd = KEY;
        len = sizeof(Key_Body);
    }
    MouseKeyType type;
    uint16_t  key;
};

struct Wheel_Body : public packet_head
{
    Wheel_Body()
        :packet_head()
    {
        cmd = WHEEL;
        len = sizeof(Wheel_Body);
    }
    int8_t wheel;
};

struct MouseMove_Body : public packet_head
{
    MouseMove_Body()
        :packet_head()
    {
        cmd = MOUSEMOVE;
        len = sizeof(MouseMove_Body);
    }
    uint8_t xl_ratio;
    uint8_t xr_ratio;
    uint8_t yl_ratio;
    uint8_t yr_ratio;
};

struct Mouse_Body : public packet_head
{
    Mouse_Body()
        :packet_head()
    {
        cmd = MOUSE;
        len = sizeof(Mouse_Body);
        type = PRESS;
        mouseButtons = NoButton;
    }
    MouseKeyType type;
    MouseType mouseButtons;
};

// ---------------- 心跳 ----------------
struct Heartbeat_Body : public packet_head
{
    Heartbeat_Body() : packet_head()
    {
        cmd = HEARTBEAT;
        len = sizeof(Heartbeat_Body);
        timestamp = 0;
    }
    uint64_t timestamp;
};

struct HeartbeatReply_Body : public packet_head
{
    HeartbeatReply_Body() : packet_head()
    {
        cmd = HEARTBEAT;
        len = sizeof(HeartbeatReply_Body);
        timestamp = 0;
    }
    uint64_t timestamp;
};

// ---------------- 遥操作指令 ----------------
// 控制端 -> 服务端 -> 被控端；按固定频率（50Hz）发送，带序号与时间戳，最新生效
struct Velocity_Body : public packet_head
{
    Velocity_Body() : packet_head()
    {
        cmd = VELOCITY;
        len = sizeof(Velocity_Body);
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

struct Gimbal_Body : public packet_head
{
    Gimbal_Body() : packet_head()
    {
        cmd = GIMBAL;
        len = sizeof(Gimbal_Body);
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
struct Estop_Body : public packet_head
{
    Estop_Body() : packet_head()
    {
        cmd = ESTOP;
        len = sizeof(Estop_Body);
        reason = ESTOP_OPERATOR;
        state = ESTOP_TRIGGERED;
    }
    uint8_t reason;      // EstopReason
    uint8_t state;       // EstopState
};

// 机器人状态遥测：被控端 -> 服务端 -> 拉流端（10Hz）
struct RobotState_Body : public packet_head
{
    RobotState_Body() : packet_head()
    {
        cmd = ROBOTSTATE;
        len = sizeof(RobotState_Body);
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
struct RecordCtrl_Body : public packet_head
{
    RecordCtrl_Body() : packet_head()
    {
        cmd = RECORD_CTRL;
        len = sizeof(RecordCtrl_Body);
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
struct DeviceList_Body : public packet_head
{
    DeviceList_Body() : packet_head()
    {
        cmd = LIST_DEVICES;
        len = sizeof(DeviceList_Body);
        count = 0;
        devices.fill('\0');
    }

    void SetDevices(const std::string& s) { CopyToFixed(devices, s); }
    std::string GetDevices() const { return std::string(devices.data(), strnlen(devices.data(), devices.size())); }

    uint16_t count;
    std::array<char, 256> devices;
};

#pragma pack(pop)
#endif // DEFIN_H
