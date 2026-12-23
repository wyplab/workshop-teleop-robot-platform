#ifndef _CONNECTIONMANAGER_H_
#define _CONNECTIONMANAGER_H_
#include <unordered_map>
#include <vector>
#include <string>
#include <utility>
#include <memory>
#include <mutex>
#include <functional>
#include "../EdoyunNet/TcpConnection.h"
#include "define.h"

// 断线会话记录：宽限期内保留订阅关系，重连时恢复
struct OfflineRecord
{
    std::vector<std::string> peers;
    std::string streamAddress;
    RoleState role = NONE;
    int64_t deadline = 0;   // 过期时刻（毫秒）
};

class ConnectionManager
{
public:
    ~ConnectionManager();
    static ConnectionManager* GetInstance();

public:
    // 在线连接：按 code 增删查
    void AddConn(const std::string& code, const TcpConnection::Ptr conn);
    void RmvConn(const std::string& code);
    TcpConnection::Ptr QueryConn(const std::string& code);
    uint32_t Size();

    // 遍历所有在线连接（持有锁期间执行，回调里不要再调本类接口）
    void ForEach(const std::function<void(const std::string&, const TcpConnection::Ptr&)>& fn);

    // 断线会话
    void MarkOffline(const std::string& code, OfflineRecord record);
    bool TakeOffline(const std::string& code, OfflineRecord& record);
    std::vector<std::pair<std::string, OfflineRecord>> TakeExpired(int64_t now);

private:
    ConnectionManager();
    void Close();

    std::mutex mutex_;
    static std::unique_ptr<ConnectionManager> instance_;
    std::unordered_map<std::string, TcpConnection::Ptr> connMaps_;
    std::unordered_map<std::string, OfflineRecord> offlineMaps_;
};
#endif
