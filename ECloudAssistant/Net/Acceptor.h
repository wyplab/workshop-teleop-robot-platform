#ifndef _ACCEPTOR_H_
#define _ACCEPTOR_H_
#include <functional>
#include <memory>
#include <string>
#include "Channel.h"
#include "TcpSocket.h"

class EventLoop;

typedef std::function<void(int)> NewConnectCallback;

class Acceptor
{
public:
    explicit Acceptor(EventLoop* eventloop);
    ~Acceptor();

    inline void SetNewConnectCallback(const NewConnectCallback& cb) { new_connectCb_ = cb; }

    int Listen(std::string ip, uint16_t port);
    void Close();

private:
    void OnAccept();

    EventLoop* loop_ = nullptr;
    ChannelPtr channelPtr_ = nullptr;
    std::shared_ptr<TcpSocket> tcp_socket_;
    NewConnectCallback new_connectCb_;
};
#endif
