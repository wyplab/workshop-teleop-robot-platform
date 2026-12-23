#ifndef _ORMMANAGER_H_
#define _ORMMANAGER_H_
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <mysql/mysql.h>

// 用户记录值类型（替代原返回已释放 MYSQL_ROW 的悬空指针做法）
struct UserRecord
{
    std::string name;
    std::string account;
    std::string password;
    std::string code;
    int online = 0;
    long recently_login = 0;
    std::string sig_server;
};

class ORMManager
{
public:
    ~ORMManager();
    static ORMManager* GetInstance(); // 全局单例

    bool IsUsingMysql() const { return mysql_connected_; }

    bool UserRegister(const std::string& name,
                      const std::string& account,
                      const std::string& password,
                      const std::string& usercode,
                      const std::string& sig_server);
    bool FindUser(const std::string& usercode, UserRecord& out);
    bool UpdateUserLogin(const std::string& usercode, int online, long recently_login, const std::string& sig_server);
    void UserDestroy(const std::string& usercode);

private:
    ORMManager();
    std::string EscapeMysqlLocked(const std::string& input);

    mutable std::mutex mutex_;
    MYSQL mysql_;
    bool mysql_connected_ = false;
    // MySQL 不可用时的开发态内存存储回退，支持完整注册/登录联调
    std::unordered_map<std::string, UserRecord> mem_users_;

    static std::unique_ptr<ORMManager> instance_;
};
#endif
