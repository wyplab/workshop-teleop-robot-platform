#include "SigConnection.h"
#include "IControlledAgent.h"
#include "../common/teleop_protocol.h"
#include <QDebug>
#include <QGuiApplication>
#include <windows.h>
#include <chrono>

int streamIndex = 1;

namespace
{
    int64_t NowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // 进程级单调递增控制序号：重连换新 SigConnection 时不会回退到 1
    std::atomic<uint32_t> g_cmd_seq{0};
    std::atomic<uint32_t> g_ctrl_instance{0};

    QString MakeDefaultControllerCode()
    {
        const uint32_t pidPart = static_cast<uint32_t>(GetCurrentProcessId()) % 10000;
        const uint32_t idxPart = (++g_ctrl_instance) % 100;
        return QString("C%1%2").arg(pidPart, 4, 10, QChar('0')).arg(idxPart, 2, 10, QChar('0'));
    }

    // 心跳间隔与客户端判定超时
    const uint32_t kHeartbeatIntervalMs = 5000;
    const int64_t  kHeartbeatTimeoutMs  = 15000;
}

int64_t SigConnection::SteadyNowMs()
{
    return NowMs();
}

SigConnection::SigConnection(TaskScheduler* scheduler,
                             int sockfd,
                             const QString& code,
                             const UserType& type,
                             bool autoJoin,
                             const QString& selfCode)
    : TcpConnection(scheduler, sockfd)
    , quit_(false)
    , state_(NONE)
    , code_(code)
    , self_code_(selfCode)
    , type_(type)
    , last_server_reply_ms_(0)
{
    if (self_code_.isEmpty())
    {
        self_code_ = (type_ == CONTROLLED) ? code_ : MakeDefaultControllerCode();
    }

    //设置回调函数
    SetReadCallback([this](std::shared_ptr<TcpConnection>, BufferReader& buffer) {
        return this->OnRead(buffer);
    });
    //关闭回调
    SetCloseCallback([this](std::shared_ptr<TcpConnection>) {
        this->OnClose();
    });

    screen_ = QGuiApplication::primaryScreen();
    if (autoJoin)
    {
        Start();
    }
}

void SigConnection::Start()
{
    if (!join_sent_)
    {
        join_sent_ = true;
        Join();
    }
}

SigConnection::~SigConnection()
{
    StopHeartbeat();
}

bool SigConnection::OnRead(BufferReader& buffer)
{
    // 只有真正消费掉一个完整包才继续循环。
    // 原实现 while(ReadableBytes() > 0) 在半包时 HandleMessage 直接返回，
    // 缓冲区一个字节都没动，于是原地死循环。
    while (buffer.ReadableBytes() >= sizeof(packet_head))
    {
        if (!HandleMessage(buffer))
        {
            break;
        }
    }
    return !protocol_error_;
}

void SigConnection::OnClose()
{
    quit_ = true;
    StopHeartbeat();
    if (disconnectCb_)
    {
        disconnectCb_();
    }
}

bool SigConnection::HandleMessage(BufferReader& buffer)
{
    if (buffer.ReadableBytes() < sizeof(packet_head))
    {
        return false;
    }

    const packet_head* head = reinterpret_cast<const packet_head*>(buffer.Peek());

    // len 非法时如果不拦，buffer.Retrieve(0) 会让调用方原地死循环
    if (head->len < sizeof(packet_head))
    {
        protocol_error_ = true;
        return false;
    }

    if (buffer.ReadableBytes() < head->len)
    {
        return false;   // 半包，等下一次数据
    }

    switch (head->cmd)
    {
    case JOIN:
        doJoin(head); //处理创建房间
        break;
    case PLAYSTREAM:
        doPlayStream(head);
        break;
    case CREATESTREAM:
        doCtreatStream(head);
        break;
    case DELETESTREAM:
        doDeleteStream(head);
        break;
    case MOUSE:
        doMouseEvent(head);
        break;
    case MOUSEMOVE:
        doMouseMoveEvent(head);
        break;
    case KEY:
        doKeyEvent(head);
        break;
    case WHEEL:
        doWheelEvent(head);
        break;
    case HEARTBEAT:
        doHeartbeat(head);
        break;
    case VELOCITY:
        doVelocity(head);
        break;
    case GIMBAL:
        doGimbal(head);
        break;
    case ESTOP:
        doEstop(head);
        break;
    case ROBOTSTATE:
        doRobotState(head);
        break;
    case RECORD_CTRL:
        doRecordCtrl(head);
        break;
    case LIST_DEVICES:
        doDeviceList(head);
        break;
    default:
        break;
    }

    // 上面的处理函数只能读 Peek 出来的内容，到这里才真正消费
    buffer.Retrieve(head->len);
    return true;
}

qint32 SigConnection::Join()
{
    if (state_.load() != NONE)
    {
        return -1;
    }

    Join_body body;
    body.SetId(self_code_.toStdString());
    qDebug() << "[Sig] 发送 JOIN self=" << self_code_ << "target=" << code_
             << "role=" << (type_ == CONTROLLING ? "CONTROLLING" : "CONTROLLED");

    this->Send(reinterpret_cast<const char*>(&body), body.len);
    return 0;
}

qint32 SigConnection::obtainStream()
{
    if (state_.load() == IDLE && type_ == CONTROLLING)
    {
        ObtainStream_body body;
        body.SetId(code_.toStdString());
        this->Send(reinterpret_cast<const char*>(&body), body.len);
        return 0;
    }
    return -1;
}

void SigConnection::doJoin(const packet_head* data)
{
    if (data->len < sizeof(JoinReply_body))
    {
        return;
    }
    const JoinReply_body* reply = reinterpret_cast<const JoinReply_body*>(data);
    if (reply->result != SUCCESSFUL)
    {
        qWarning() << "[Sig] JOIN 失败 self=" << self_code_ << "result=" << reply->result;
        return;
    }

    state_.store(IDLE);
    last_server_reply_ms_.store(NowMs());

    // 加入成功即开始上报心跳
    StartHeartbeat();

    if (type_ == CONTROLLING)
    {
        if (obtainStream() != 0)
        {
            qDebug() << "[Sig] 获取流请求发送失败";
        }
        else
        {
            state_.store(PULLER);
            qDebug() << "[Sig] 获取流请求发送成功 target=" << code_;
        }
    }
}

void SigConnection::doPlayStream(const packet_head* data)
{
    if (data->len < sizeof(PlayStream_body))
    {
        return;
    }
    if (state_.load() == PULLER && type_ == CONTROLLING)
    {
        const PlayStream_body* playStream = reinterpret_cast<const PlayStream_body*>(data);
        if (playStream->result == SUCCESSFUL)
        {
            QString addr = QString::fromStdString(playStream->GetstreamAddres());
            qDebug() << "[Sig] 收到播放地址:" << addr;
            if (startStreamCb_)
            {
                startStreamCb_(addr);
            }
        }
        else
        {
            qWarning() << "[Sig] 播放流失败 result=" << playStream->result;
        }
    }
}

void SigConnection::doCtreatStream(const packet_head* data)
{
    if (state_.load() == IDLE && type_ == CONTROLLED)
    {
        CreateStreamReply_body reply;
        QString streamAddr;
        if (data->len >= sizeof(CreateStream_body))
        {
            const CreateStream_body* req = reinterpret_cast<const CreateStream_body*>(data);
            streamAddr = QString::fromStdString(req->GetstreamAddres());
        }
        if (streamAddr.isEmpty())
        {
            QString base = qEnvironmentVariable("ECLOUD_RTMP_BASE", "rtmp://127.0.0.1:1935/live");
            while (base.endsWith('/')) base.chop(1);
            streamAddr = base + "/" + (code_.isEmpty() ? QString::number(++streamIndex) : code_);
        }

        if (startStreamCb_)
        {
            if (startStreamCb_(streamAddr))
            {
                reply.SetstreamAddres(streamAddr.toStdString());
                reply.SetCode(SUCCESSFUL);
                qDebug() << "[Sig] 推流启动成功:" << streamAddr;
                this->Send(reinterpret_cast<const char*>(&reply), reply.len);
                state_.store(PUSHER);
            }
            else
            {
                qWarning() << "[Sig] 推流启动失败:" << streamAddr;
                reply.SetCode(SERVER_ERROR);
                this->Send(reinterpret_cast<const char*>(&reply), reply.len);
            }
        }
    }
}

void SigConnection::doDeleteStream(const packet_head* data)
{
    if (data->len < sizeof(DeleteStream_body))
    {
        return;
    }
    const DeleteStream_body* body = reinterpret_cast<const DeleteStream_body*>(data);
    qDebug() << "[Sig] 收到 DELETESTREAM remain=" << body->streamCount;
    if (body->streamCount == 0)
    {
        if (stopStreamCb_)
        {
            stopStreamCb_();
        }
    }
}

void SigConnection::doHeartbeat(const packet_head* data)
{
    const Heartbeat_body* body = reinterpret_cast<const Heartbeat_body*>(data);
    (void)body;
    last_server_reply_ms_.store(NowMs());
}

void SigConnection::doVelocity(const packet_head* data)
{
    if (type_ != CONTROLLED || data->len < sizeof(Velocity_body))
    {
        return;
    }
    const Velocity_body* body = reinterpret_cast<const Velocity_body*>(data);
    if (controlled_agent_)
    {
        controlled_agent_->OnVelocity(body->seq, body->timestamp, body->linear, body->angular);
    }
}

void SigConnection::doGimbal(const packet_head* data)
{
    if (type_ != CONTROLLED || data->len < sizeof(Gimbal_body))
    {
        return;
    }
    const Gimbal_body* body = reinterpret_cast<const Gimbal_body*>(data);
    if (controlled_agent_)
    {
        controlled_agent_->OnGimbal(body->seq, body->timestamp, body->pan, body->tilt);
    }
}

void SigConnection::doEstop(const packet_head* data)
{
    if (type_ != CONTROLLED || data->len < sizeof(Estop_body))
    {
        return;
    }
    const Estop_body* body = reinterpret_cast<const Estop_body*>(data);
    if (controlled_agent_)
    {
        controlled_agent_->OnEstop(body->state, body->reason);
    }
}

void SigConnection::doRobotState(const packet_head* data)
{
    if (type_ != CONTROLLING || data->len < sizeof(RobotState_body))
    {
        return;
    }
    if (robotStateCb_)
    {
        robotStateCb_(*reinterpret_cast<const RobotState_body*>(data));
    }
}

void SigConnection::doRecordCtrl(const packet_head* data)
{
    if (data->len < sizeof(RecordCtrl_body))
    {
        return;
    }
    const RecordCtrl_body* body = reinterpret_cast<const RecordCtrl_body*>(data);
    qDebug() << "[Sig] 收到 RECORD_CTRL 回执 action=" << body->action
             << "result=" << body->result
             << "recording=" << body->recording
             << "detail=" << QString::fromStdString(body->GetDetail());
    if (recordStatusCb_)
    {
        recordStatusCb_(*body);
    }
}

void SigConnection::doDeviceList(const packet_head* data)
{
    if (data->len < sizeof(DeviceList_body))
    {
        return;
    }
    const DeviceList_body* body = reinterpret_cast<const DeviceList_body*>(data);
    const QString raw = QString::fromStdString(body->GetDevices());
    QStringList list = raw.split(',', Qt::SkipEmptyParts);
    for (QString& s : list) s = s.trimmed();
    list.removeAll(QString());
    qDebug() << "[Sig] 收到在线设备列表:" << list;
    if (deviceListCb_)
    {
        deviceListCb_(list);
    }
}

void SigConnection::SendVelocity(float linear, float angular)
{
    Velocity_body body;
    body.seq = ++g_cmd_seq;
    body.timestamp = static_cast<uint64_t>(NowMs());
    body.linear = linear;
    body.angular = angular;
    this->Send(reinterpret_cast<const char*>(&body), body.len);
}

void SigConnection::SendGimbal(float pan, float tilt)
{
    Gimbal_body body;
    body.seq = ++g_cmd_seq;
    body.timestamp = static_cast<uint64_t>(NowMs());
    body.pan = pan;
    body.tilt = tilt;
    this->Send(reinterpret_cast<const char*>(&body), body.len);
}

void SigConnection::SendEstop(uint8_t state, uint8_t reason)
{
    Estop_body body;
    body.state = state;
    body.reason = reason;
    this->Send(reinterpret_cast<const char*>(&body), body.len);
}

void SigConnection::SendRecordCtrl(uint8_t action, const std::string& tag)
{
    RecordCtrl_body body;
    body.action = action;
    body.seq = ++g_cmd_seq;
    body.timestamp = static_cast<uint64_t>(NowMs());
    if (!tag.empty())
    {
        body.SetTag(tag);
    }
    qDebug() << "[Sig] 发送 RECORD_CTRL action=" << static_cast<int>(action)
             << "seq=" << body.seq << "tag=" << QString::fromStdString(tag);
    this->Send(reinterpret_cast<const char*>(&body), body.len);
}

void SigConnection::SendListDevices()
{
    DeviceList_body req;
    this->Send(reinterpret_cast<const char*>(&req), req.len);
}

void SigConnection::StartHeartbeat()
{
    if (heartbeat_timer_ != 0 || task_schduler_ == nullptr)
    {
        return;
    }

    last_server_reply_ms_.store(NowMs());

    // 用 weak_ptr 捕获：连接销毁后定时器要能自己停下来
    std::weak_ptr<SigConnection> weak =
        std::static_pointer_cast<SigConnection>(shared_from_this());

    heartbeat_timer_ = task_schduler_->AddTimer([weak]() -> bool {
        std::shared_ptr<SigConnection> self = weak.lock();
        if (!self || self->IsClosed())
        {
            return false;   // 连接已销毁，停止重复
        }

        const int64_t now = NowMs();
        const int64_t lastReply = self->last_server_reply_ms_.load();
        if (lastReply > 0 && (now - lastReply) > kHeartbeatTimeoutMs)
        {
            qWarning() << "[Sig] 服务端心跳应答超时，主动断开连接";
            self->DisConnect();
            return false;
        }

        Heartbeat_body body;
        body.timestamp = static_cast<uint64_t>(now);
        self->Send(reinterpret_cast<const char*>(&body), body.len);
        return true;
    }, kHeartbeatIntervalMs);
}

void SigConnection::StopHeartbeat()
{
    if (heartbeat_timer_ != 0 && task_schduler_ != nullptr)
    {
        task_schduler_->RemoveTimer(heartbeat_timer_);
    }
    heartbeat_timer_ = 0;
}

void SigConnection::doMouseEvent(const packet_head* data)
{
    const Mouse_body* body = reinterpret_cast<const Mouse_body*>(data);
    DWORD dwFlags = 0;
    if (body->type == PRESS)
    {
        dwFlags |= (body->mouseButtons & MouseType::LeftButton) ? MOUSEEVENTF_LEFTDOWN : 0;
        dwFlags |= (body->mouseButtons & MouseType::RightButton) ? MOUSEEVENTF_RIGHTDOWN : 0;
        dwFlags |= (body->mouseButtons & MouseType::MiddleButton) ? MOUSEEVENTF_MIDDLEDOWN : 0;
    }
    else if (body->type == RELEASE)
    {
        dwFlags |= (body->mouseButtons & MouseType::LeftButton) ? MOUSEEVENTF_LEFTUP : 0;
        dwFlags |= (body->mouseButtons & MouseType::RightButton) ? MOUSEEVENTF_RIGHTUP : 0;
        dwFlags |= (body->mouseButtons & MouseType::MiddleButton) ? MOUSEEVENTF_MIDDLEUP : 0;
    }

    if (dwFlags != 0)
    {
        INPUT input = {0};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = dwFlags;
        SendInput(1, &input, sizeof(input));
    }
}

void SigConnection::doMouseMoveEvent(const packet_head* data)
{
    const MouseMove_body* body = reinterpret_cast<const MouseMove_body*>(data);

    if (screen_ == nullptr)
    {
        return;
    }

    double combined_x = (static_cast<double>(body->xl_ratio) + (static_cast<double>(body->xr_ratio) / 100.0f)) / 100.0f;
    double combined_y = (static_cast<double>(body->yl_ratio) + (static_cast<double>(body->yr_ratio) / 100.0f)) / 100.0f;

    int x = static_cast<int>(combined_x * screen_->size().width() / screen_->devicePixelRatio());
    int y = static_cast<int>(combined_y * screen_->size().height() / screen_->devicePixelRatio());
    QCursor::setPos(x, y);
}

void SigConnection::doKeyEvent(const packet_head* data)
{
    const Key_body* body = reinterpret_cast<const Key_body*>(data);
    DWORD vk = body->key;
    qDebug() << "key: " << vk;

    INPUT input[1];
    ZeroMemory(input, sizeof(input));

    int op = body->type ? KEYEVENTF_KEYUP : 0;
    input[0].type = INPUT_KEYBOARD;
    input[0].ki.wVk = static_cast<WORD>(vk);
    input[0].ki.dwFlags = op;
    input[0].ki.wScan = MapVirtualKey(vk, 0);
    input[0].ki.time = 0;
    input[0].ki.dwExtraInfo = 0;
    SendInput(1, input, sizeof(input));
}

void SigConnection::doWheelEvent(const packet_head* data)
{
    const Wheel_body* body = reinterpret_cast<const Wheel_body*>(data);

    INPUT input = {0};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    input.mi.mouseData = body->wheel * 240;
    SendInput(1, &input, sizeof(input));
}
