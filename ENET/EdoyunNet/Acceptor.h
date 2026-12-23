#include <functional>
#include <memory>
#include "Channel.h"
#include "TcpSocket.h"

class EventLoop;

typedef std::function<void(int)> NewConnectCallback;

class Acceptor
{
public:
    // 绑定事件循环，   初始化底层监听套接字 tcp_socket_；
    Acceptor(EventLoop* eventloop);
    ~Acceptor();

    // 接收上层（如 TcpServer）传入的回调函数，保存到 new_connectCb_，
    // 实现 “接受连接后触发上层逻辑”；
    inline void SetNewConnectCallback(const NewConnectCallback& cb)
    {new_connectCb_ = cb;};

    // 完成 “创建 fd → 绑定 IP / 端口 → 开始监听 → 注册事件” 全流程；
    int Listen(std::string ip,uint16_t port);
    // 释放监听 fd，从 EventLoop 移除事件通道，避免资源泄漏；
    void Close();
private:
    void OnAccept();
    // 
    EventLoop* loop_ = nullptr;
    ChannelPtr channelPtr_ = nullptr;;
    std::shared_ptr<TcpSocket> tcp_socket_;
    NewConnectCallback new_connectCb_;
};