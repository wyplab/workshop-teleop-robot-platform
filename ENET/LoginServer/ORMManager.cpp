#include "ORMManager.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

std::unique_ptr<ORMManager> ORMManager::instance_ = nullptr;

ORMManager::ORMManager()
{
    mysql_init(&mysql_);

    unsigned int timeout = 2;
    mysql_options(&mysql_, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);

    const char* dbHost = std::getenv("LOGIN_DB_HOST");
    const char* dbUser = std::getenv("LOGIN_DB_USER");
    const char* dbPass = std::getenv("LOGIN_DB_PASS");
    const char* dbName = std::getenv("LOGIN_DB_NAME");
    const char* memOnly = std::getenv("LOGIN_MEMORY_DB");

    if (!memOnly || std::string(memOnly) != "1")
    {
        if (mysql_real_connect(&mysql_,
                               dbHost ? dbHost : "127.0.0.1",
                               dbUser ? dbUser : "root",
                               dbPass ? dbPass : "123456",
                               dbName ? dbName : "users",
                               3306, nullptr, 0) != nullptr)
        {
            mysql_connected_ = true;
            printf("[ORM] 连接 MySQL 成功\n");
        }
        else
        {
            printf("[ORM] MySQL 不可用 (%s)，自动回退至内存账户库（开发联调模式）\n",
                   mysql_error(&mysql_));
        }
    }
    else
    {
        printf("[ORM] 已启用内存账户库模式 (LOGIN_MEMORY_DB=1)\n");
    }

    if (!mysql_connected_)
    {
        // 预置与 Qt LoginWgt 默认输入匹配的测试账号，便于端到端 GUI 登录联调
        UserRecord demo;
        demo.name = "operator01";
        demo.account = "17378161017";
        demo.password = "12345678";
        demo.code = "345";
        demo.online = 0;
        demo.recently_login = 0;
        demo.sig_server = "127.0.0.1";
        mem_users_[demo.code] = demo;
    }
}

ORMManager::~ORMManager()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (mysql_connected_)
    {
        mysql_close(&mysql_);
        mysql_connected_ = false;
    }
}

ORMManager* ORMManager::GetInstance()
{
    static std::once_flag flag;
    std::call_once(flag, []() {
        instance_.reset(new ORMManager());
    });
    return instance_.get();
}

std::string ORMManager::EscapeMysqlLocked(const std::string& input)
{
    std::vector<char> buf(input.size() * 2 + 1, 0);
    unsigned long len = mysql_real_escape_string(&mysql_, buf.data(), input.c_str(), input.size());
    return std::string(buf.data(), len);
}

bool ORMManager::UserRegister(const std::string& name,
                              const std::string& account,
                              const std::string& password,
                              const std::string& usercode,
                              const std::string& sig_server)
{
    auto now = std::chrono::system_clock::now();
    long nowTimestamp = static_cast<long>(
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count());

    std::lock_guard<std::mutex> lock(mutex_);
    if (!mysql_connected_)
    {
        if (mem_users_.find(usercode) != mem_users_.end())
        {
            return false;
        }
        UserRecord rec;
        rec.name = name;
        rec.account = account;
        rec.password = password;
        rec.code = usercode;
        rec.online = 0;
        rec.recently_login = nowTimestamp;
        rec.sig_server = sig_server;
        mem_users_[usercode] = rec;
        printf("[ORM-Mem] 注册成功 code=%s account=%s\n", usercode.c_str(), account.c_str());
        return true;
    }

    std::string eName = EscapeMysqlLocked(name);
    std::string eAcc  = EscapeMysqlLocked(account);
    std::string ePass = EscapeMysqlLocked(password);
    std::string eCode = EscapeMysqlLocked(usercode);
    std::string eSig  = EscapeMysqlLocked(sig_server);

    char query[1536];
    std::snprintf(query, sizeof(query),
                  "INSERT INTO clients (USER_NAME, USER_ACOUNT, USER_PASSWD, USER_CODE, USER_ONLINE, USER_RECENTLY_LOGIN, USER_SVR_MOUNT) "
                  "VALUES ('%s', '%s', '%s', '%s', 0, %ld, '%s')",
                  eName.c_str(), eAcc.c_str(), ePass.c_str(), eCode.c_str(), nowTimestamp, eSig.c_str());
    if (mysql_query(&mysql_, query) != 0)
    {
        printf("[ORM] Insert failed: %s\n", mysql_error(&mysql_));
        return false;
    }
    return true;
}

bool ORMManager::FindUser(const std::string& usercode, UserRecord& out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mysql_connected_)
    {
        auto it = mem_users_.find(usercode);
        if (it == mem_users_.end())
        {
            return false;
        }
        out = it->second;
        return true;
    }

    std::string eCode = EscapeMysqlLocked(usercode);
    char query[512];
    std::snprintf(query, sizeof(query),
                  "SELECT USER_NAME, USER_ACOUNT, USER_PASSWD, USER_CODE, USER_ONLINE, USER_RECENTLY_LOGIN, USER_SVR_MOUNT "
                  "FROM clients WHERE USER_CODE = '%s' LIMIT 1",
                  eCode.c_str());
    if (mysql_query(&mysql_, query) != 0)
    {
        printf("[ORM] Select failed: %s\n", mysql_error(&mysql_));
        return false;
    }

    MYSQL_RES* res = mysql_store_result(&mysql_);
    if (!res)
    {
        return false;
    }

    bool found = false;
    MYSQL_ROW row = mysql_fetch_row(res);
    if (row)
    {
        // 在 mysql_free_result 之前把所有字段拷贝到 std::string，避免悬空指针
        out.name           = row[0] ? row[0] : "";
        out.account        = row[1] ? row[1] : "";
        out.password       = row[2] ? row[2] : "";
        out.code           = row[3] ? row[3] : "";
        out.online         = row[4] ? std::atoi(row[4]) : 0;
        out.recently_login = row[5] ? std::atol(row[5]) : 0;
        out.sig_server     = row[6] ? row[6] : "";
        found = true;
    }
    mysql_free_result(res);
    return found;
}

bool ORMManager::UpdateUserLogin(const std::string& usercode, int online, long recently_login, const std::string& sig_server)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mysql_connected_)
    {
        auto it = mem_users_.find(usercode);
        if (it == mem_users_.end())
        {
            return false;
        }
        it->second.online = online;
        it->second.recently_login = recently_login;
        it->second.sig_server = sig_server;
        return true;
    }

    std::string eCode = EscapeMysqlLocked(usercode);
    std::string eSig  = EscapeMysqlLocked(sig_server);
    char query[512];
    std::snprintf(query, sizeof(query),
                  "UPDATE clients SET USER_ONLINE = %d, USER_RECENTLY_LOGIN = %ld, USER_SVR_MOUNT = '%s' WHERE USER_CODE = '%s'",
                  online, recently_login, eSig.c_str(), eCode.c_str());
    if (mysql_query(&mysql_, query) != 0)
    {
        printf("[ORM] Update failed: %s\n", mysql_error(&mysql_));
        return false;
    }
    return true;
}

void ORMManager::UserDestroy(const std::string& usercode)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mysql_connected_)
    {
        mem_users_.erase(usercode);
        return;
    }

    std::string eCode = EscapeMysqlLocked(usercode);
    char query[512];
    std::snprintf(query, sizeof(query), "DELETE FROM clients WHERE USER_CODE = '%s'", eCode.c_str());
    if (mysql_query(&mysql_, query) != 0)
    {
        printf("[ORM] Delete failed: %s\n", mysql_error(&mysql_));
    }
}
