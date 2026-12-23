#ifndef _DEFINE_H_
#define _DEFINE_H_
#include <cstdint>
#include <string>
#include <array>
#include <cstring>
#include <algorithm>
#include <sys/sysinfo.h>

#pragma pack(push,1)

// 定长字符数组安全拷贝：保证 '\0' 结尾
template <size_t N>
inline void LoginCopyFixed(std::array<char, N>& dst, const std::string& src)
{
    size_t n = std::min(src.size(), N - 1);
    if(n > 0)
    {
        std::memcpy(dst.data(), src.data(), n);
    }
    dst[n] = '\0';
}

enum Cmd : uint16_t
{
    Minotor,
    ERROR,
    Login,
    Register,
    Destory,
};

enum ResultCode
{
    S_OK = 0,
    SERVER_ERROR,
    REQUEST_TIMEOUT,
    ALREADY_REDISTERED,
    USER_DISAPPEAR,
    ALREADY_LOGIN,
    VERFICATE_FAILED,
};

struct packet_head
{
    packet_head() : len(0), cmd(0) {}
    uint16_t len;
    uint16_t cmd;
};

struct UserRegister : public packet_head
{
    UserRegister() : packet_head()
    {
        cmd = Register;
        len = sizeof(UserRegister);
        code.fill('\0');
        name.fill('\0');
        count.fill('\0');
        passwd.fill('\0');
        timestamp = 0;
    }

    void SetCode(const std::string& str)   { LoginCopyFixed(code, str); }
    std::string GetCode() const            { return std::string(code.data()); }
    void SetName(const std::string& str)   { LoginCopyFixed(name, str); }
    std::string GetName() const            { return std::string(name.data()); }
    void SetCount(const std::string& str)  { LoginCopyFixed(count, str); }
    std::string GetCount() const           { return std::string(count.data()); }
    void SetPasswd(const std::string& str) { LoginCopyFixed(passwd, str); }
    std::string GetPasswd() const          { return std::string(passwd.data()); }

    std::array<char, 20> code;
    std::array<char, 20> name;
    std::array<char, 12> count;
    std::array<char, 20> passwd;
    uint64_t timestamp;
};

struct UserLogin : public packet_head
{
    UserLogin() : packet_head()
    {
        cmd = Login;
        len = sizeof(UserLogin);
        code.fill('\0');
        count.fill('\0');
        passwd.fill('\0');
        timestamp = 0;
    }

    void SetCode(const std::string& str)   { LoginCopyFixed(code, str); }
    std::string GetCode() const            { return std::string(code.data()); }
    void SetCount(const std::string& str)  { LoginCopyFixed(count, str); }
    std::string GetCount() const           { return std::string(count.data()); }
    void SetPasswd(const std::string& str) { LoginCopyFixed(passwd, str); }
    std::string GetPasswd() const          { return std::string(passwd.data()); }

    std::array<char, 20> code;
    std::array<char, 12> count;
    std::array<char, 33> passwd;   // Md5
    uint64_t timestamp;
};

struct RegisterResult : public packet_head
{
    RegisterResult() : packet_head()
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

    void SetIp(const std::string& str) { LoginCopyFixed(ctrSvrIp, str); }
    std::string GetIp() const          { return std::string(ctrSvrIp.data()); }

    ResultCode resultCode;
    uint16_t port;
    std::array<char, 16> ctrSvrIp;
};

struct UserDestory : public packet_head
{
    UserDestory() : packet_head()
    {
        cmd = Destory;
        len = sizeof(UserDestory);
        code.fill('\0');
    }

    void SeCode(const std::string& str) { LoginCopyFixed(code, str); }
    std::string GetCode() const         { return std::string(code.data()); }

    std::array<char, 20> code;
};

struct Monitor_body : public packet_head
{
    Monitor_body() : packet_head()
    {
        cmd = Minotor;
        len = sizeof(Monitor_body);
        mem = 0;
        ip.fill('\0');
        port = 0;
    }

    void SetIp(const std::string& str) { LoginCopyFixed(ip, str); }
    std::string GetIp() const          { return std::string(ip.data()); }

    uint8_t mem;          // 内存占用百分比，用于负载排序
    std::array<char, 16> ip;
    uint16_t port;
};

#pragma pack(pop)
#endif
