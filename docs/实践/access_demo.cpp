// 第三章。读取真实头文件；选点、时间判断与收帧为独立教学模型。无网络或数据库。
#include <algorithm>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef SIGNAL_LAYOUT
#include "../../ENET/SigServer/define.h"
using List = DeviceList_body;
#else
#include "../../ECloudAssistant/UI/tool/defin.h"
using List = DeviceList_Body;
#endif

static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void checkList() {
    List reply;
    static_assert(sizeof(List) == 262, "device list layout");
    require(reply.cmd == 20 && reply.len == sizeof(List), "list header");
    for (int n : {0, 2, 32, 33}) {
        std::string csv;
        for (int i = 1; i <= n; ++i) {
            if (!csv.empty()) csv += ',';
            csv += "robot" + std::to_string(100 + i).substr(1);
        }
        List msg;
        msg.count = static_cast<uint16_t>(n);
        msg.SetDevices(csv);
        auto text = msg.GetDevices();
        require(text == csv.substr(0, 255), "list prefix");
        int shown = text.empty() ? 0 : 1 + std::count(text.begin(), text.end(), ',');
        require(shown == std::min(n, 32), "list count");
        std::cout << "count=" << msg.count << " bytes=" << csv.size()
                  << " copied=" << text.size() << " items=" << shown << '\n';
    }
}

#ifndef SIGNAL_LAYOUT
// 仅模拟节点排序；不使用客户端 Monitor_body 的默认值表示空表。
static int choose(const std::map<int, int>& usage) {
    int best = -1, lowest = 0;
    for (const auto& row : usage)
        if (best == -1 || row.second < lowest) {
            best = row.first;
            lowest = row.second;
        }
    return best;
}
static int percent(double total, double available) {
    double value = total > 0 && available > 0 ? (total - available) * 100 / total : 20;
    return static_cast<int>(std::max(0.0, std::min(100.0, value)));
}
static void checkChoice() {
    std::map<int, int> usage;
    require(choose(usage) == -1, "empty");
    usage[7] = percent(8192, 2048);
    usage[9] = percent(8192, 5120);
    require(usage[7] == 75 && usage[9] == 37 && choose(usage) == 9, "minimum");
    usage[7] = percent(8192, 5100);
    require(usage[7] == 37 && choose(usage) == 7, "tie");
    usage[11] = percent(8192, 0);
    require(usage[11] == 20 && choose(usage) == 11, "fallback");
    std::cout << "model: empty -> fd9 -> fd7 (tie) -> fd11 (fallback)\n";
    for (int delta : {-61, -60, 0, 60, 61}) {
        const int server = 1000, request = server - delta;
        const int diff = server >= request ? server - request : request - server;
        require((diff > 60) == (delta == -61 || delta == 61), "timestamp boundary");
    }
    std::cout << "model: time +/-60 accepted, +/-61 expired\n";
}

static void checkFrames() {
    static_assert(sizeof(packet_head) == 4 && sizeof(Login_Info) == 12 &&
                  sizeof(LoginReply) == 22 && sizeof(UserLogin) == 77 &&
                  sizeof(LoginResult) == 26 && sizeof(Monitor_body) == 23, "layout");
    LoginReply first;
    LoginResult second;
    require(first.cmd == Login && second.cmd == Login && Login == 2, "same command");
    std::string pending;
    std::vector<int> lengths;
    auto feed = [&](const std::string& bytes) {
        pending += bytes;
        while (pending.size() >= sizeof(packet_head)) {
            uint16_t len = 0;
            std::memcpy(&len, pending.data(), sizeof(len));
            require(len >= sizeof(packet_head), "invalid frame");
            if (pending.size() < len) break;
            lengths.push_back(len);
            pending.erase(0, len);
        }
    };
    std::string a(reinterpret_cast<const char*>(&first), sizeof first);
    std::string b(reinterpret_cast<const char*>(&second), sizeof second);
    feed(a.substr(0, 8));
    require(lengths.empty() && pending.size() == 8, "partial");
    feed(a.substr(8));
    require(lengths == std::vector<int>{22} && pending.empty(), "complete");
    // 换到第二跳后用两份合成回复单独练习粘包。
    feed(b + b);
    require(lengths == std::vector<int>({22, 26, 26}) && pending.empty(), "coalesced");
    std::cout << "client: 12/22/77/26/23; model: 8+14 -> 22, 52 -> 26+26\n";
}
#endif

int main() {
#ifndef SIGNAL_LAYOUT
    checkFrames();
    checkChoice();
#endif
    checkList();
    std::string csv;
    for (int i = 0; i < 28; ++i)
        csv += "r" + std::to_string(10000000 + i).substr(1) + ",";
    csv += "robot99";
    List reply;
    reply.count = 29;
    reply.SetDevices(csv);
    const auto text = reply.GetDevices();
    require(csv.size() == 259 && text.size() == 255 &&
            1 + std::count(text.begin(), text.end(), ',') == reply.count &&
            text.substr(text.rfind(',') + 1) == "rob", "partial identifier");
    std::cout << "count=29 items=29 last=rob (truncated)\n";
    std::cout << "PASS\n";
}
