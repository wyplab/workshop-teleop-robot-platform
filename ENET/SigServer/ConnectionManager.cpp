#include "ConnectionManager.h"

std::unique_ptr<ConnectionManager> ConnectionManager::instance_ = nullptr;

ConnectionManager::ConnectionManager()
{
}

ConnectionManager::~ConnectionManager()
{
    Close();
}

ConnectionManager *ConnectionManager::GetInstance()
{
    static std::once_flag flag;
    std::call_once(flag, []() {
        instance_.reset(new ConnectionManager());
    });
    return instance_.get();
}

void ConnectionManager::AddConn(const std::string &code, const TcpConnection::Ptr conn)
{
    if(code.empty())
    {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    connMaps_[code] = conn;
}

void ConnectionManager::RmvConn(const std::string &code)
{
    if(code.empty())
    {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    connMaps_.erase(code);
}

TcpConnection::Ptr ConnectionManager::QueryConn(const std::string &code)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto iter = connMaps_.find(code);
    if(iter != connMaps_.end())
    {
        return iter->second;
    }
    return nullptr;
}

uint32_t ConnectionManager::Size()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<uint32_t>(connMaps_.size());
}

void ConnectionManager::ForEach(
    const std::function<void(const std::string&, const TcpConnection::Ptr&)>& fn)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for(const auto& item : connMaps_)
    {
        fn(item.first, item.second);
    }
}

void ConnectionManager::MarkOffline(const std::string &code, OfflineRecord record)
{
    if(code.empty())
    {
        return;
    }
    // 宽限期由调用方设定 role/peers，这里统一给 30 秒
    if(record.deadline == 0)
    {
        record.deadline = NowMillis() + 30 * 1000;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    offlineMaps_[code] = std::move(record);
}

bool ConnectionManager::TakeOffline(const std::string &code, OfflineRecord &record)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto iter = offlineMaps_.find(code);
    if(iter == offlineMaps_.end())
    {
        return false;
    }
    record = std::move(iter->second);
    offlineMaps_.erase(iter);
    return true;
}

std::vector<std::pair<std::string, OfflineRecord>>
ConnectionManager::TakeExpired(int64_t now)
{
    std::vector<std::pair<std::string, OfflineRecord>> expired;

    std::lock_guard<std::mutex> lock(mutex_);
    for(auto iter = offlineMaps_.begin(); iter != offlineMaps_.end();)
    {
        if(iter->second.deadline <= now)
        {
            expired.emplace_back(iter->first, std::move(iter->second));
            iter = offlineMaps_.erase(iter);
        }
        else
        {
            ++iter;
        }
    }
    return expired;
}

void ConnectionManager::Close()
{
    std::lock_guard<std::mutex> lock(mutex_);
    connMaps_.clear();
    offlineMaps_.clear();
}
