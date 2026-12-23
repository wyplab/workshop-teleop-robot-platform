// 只操作独立进程中的离线记录，使用项目原版 ConnectionManager。
#include "../../ENET/SigServer/ConnectionManager.h"
#include <iostream>
int main() {
    auto db = ConnectionManager::GetInstance();
    OfflineRecord sample, out;
    sample.deadline = NowMillis() - 1;
    sample.role = PUSHER;
    sample.peers = {"viewer"};
    const auto d = sample.deadline;
    db->MarkOffline("demo", sample);
    if (!db->TakeExpired(d - 1).empty()) return 1;
    auto expired = db->TakeExpired(d);
    if (expired.size() != 1 || expired.front().first != "demo" ||
        db->TakeOffline("demo", out)) return 2;
    std::cout << "PASS sweep at deadline: removed\n";
    db->MarkOffline("demo", sample);
    if (NowMillis() <= d || !db->TakeOffline("demo", out) ||
        out.deadline != d || out.peers != sample.peers ||
        db->TakeOffline("demo", out) || !db->TakeExpired(d+1).empty()) return 3;
    std::cout << "OBSERVE past deadline before sweep: taken once\n";
}
