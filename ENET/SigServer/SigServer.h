#ifndef _SIGSERVER_H_
#define _SIGSERVER_H_
#include <memory>
#include "SimCommandWindow.h"
#include <string>
#include <mutex>
#include "../EdoyunNet/TcpServer.h"

class SigServer : public TcpServer, public std::enable_shared_from_this<SigServer>
{
public:
    static std::shared_ptr<SigServer> Create(EventLoop* eventloop);
    ~SigServer();

    // 配置下发给被控端的 RTMP 推流基地址（例如 rtmp://127.0.0.1:1935/live）
    static void SetRtmpBaseUrl(const std::string& url);
    static std::string GetRtmpBaseUrl();

private:
    static const int64_t HEARTBEAT_TIMEOUT_MS   = 15000; // 15 秒无任何上行即判定离线
    static const int64_t OFFLINE_GRACE_MS       = 30000; // 断线保留订阅关系 30 秒
    static const int64_t TELEOP_TIMEOUT_MS      = SimCommandWindow::timeoutMs;  // 遥操作指令中断 1 秒触发服务端看门狗
    static const int64_t WATCHDOG_INTERVAL_MS   = 100;   // 看门狗巡检周期 100 ms
    static const int64_t HEARTBEAT_INTERVAL_MS  = 1000;  // 心跳与离线宽限巡检周期 1 秒

    EventLoop* loop_;
    TimerId timer_id_ = 0;
    int64_t last_hb_check_ms_ = 0;

    static std::mutex rtmp_base_mutex_;
    static std::string rtmp_base_url_;

    explicit SigServer(EventLoop* eventloop);
    virtual TcpConnection::Ptr OnConnect(int socket, TaskScheduler* scheduler) override;

    // 100ms 周期巡检：看门狗（每轮）+ 心跳/离线宽限（每秒）
    void OnPeriodicCheck();
    void CheckTeleopWatchdog(int64_t now);
    void CheckHeartbeatAndOffline(int64_t now);
};
#endif
