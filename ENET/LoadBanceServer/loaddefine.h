#ifndef _LOADDEFINE_H_
#define _LOADDEFINE_H_
//
// LoadBanceServer 专用：负载排序辅助。登录链包结构（Login_Info/LoginReply/Monitor_body 等）
// 统一由 common/teleop_protocol.h 提供（经 ../LoginServer/define.h 链入），不再本地复制。
//
#include <cstdint>
#include <utility>
#include "../LoginServer/define.h"

typedef std::pair<int, Monitor_body> MonitorPair; // 旧名 MinotorPair

struct CmpByValue
{
    bool operator()(const MonitorPair& l, const MonitorPair& r) const
    {
        return l.second.mem < r.second.mem;   // 内存占用小的排前面
    }
};

#endif
