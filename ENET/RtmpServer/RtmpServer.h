#ifndef _RTMPSERVER_H_
#define _RTMPSERVER_H_
#include <mutex>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include "../EdoyunNet/TcpServer.h"
#include "rtmp.h"
#include "RtmpSession.h"

class RtmpServer : public TcpServer,
                   public Rtmp,
                   public std::enable_shared_from_this<RtmpServer>
{
public:
    using EventCallback = std::function<void(std::string type, std::string streampath)>;

    static std::shared_ptr<RtmpServer> Create(EventLoop* eventloop);
    ~RtmpServer();

    void SetEventCallback(const EventCallback& cb);
    // 设置服务端自动录像目录（非空时，每路推流自动免转码录制为标准 FLV 文件）
    void SetRecordDir(const std::string& dir);
    std::string GetRecordDir();
    // 设置服务端 FLV 关键帧分段时长（秒，0=单文件录制，>0=按关键帧切分并写 .idx 时间索引）
    void SetRecordSegmentSec(uint32_t sec);
    uint32_t GetRecordSegmentSec();

private:
    friend class RtmpConnection;

    explicit RtmpServer(EventLoop* eventloop);

    // 基于引用计数的会话管理：
    // rtmp_sessions_ 只保存 weak_ptr，各 RtmpConnection 持有强引用；
    // 最后一个客户端退出时引用计数归零，自定义删除器立即回收会话并从表里摘除，不再依赖轮询定时器。
    RtmpSession::Ptr GetSession(const std::string& stream_path);   // 不存在或已过期则新建
    RtmpSession::Ptr FindSession(const std::string& stream_path);  // 只查不建
    void OnSessionDestroyed(const std::string& stream_path);

    bool HasPublisher(const std::string& stream_path);
    bool HasSession(const std::string& stream_path);
    void NotifyEvent(std::string type, std::string stream_path);

    virtual TcpConnection::Ptr OnConnect(int socket, TaskScheduler* scheduler) override;

private:
    EventLoop* loop_;

    std::mutex mutex_;
    std::string record_dir_;
    uint32_t record_segment_sec_ = 0;
    std::unordered_map<std::string, std::weak_ptr<RtmpSession>> rtmp_sessions_;
    std::vector<EventCallback> event_callbacks_;
};
#endif
