#ifndef _LOADBANCECONNECTION_H_
#define _LOADBANCECONNECTION_H_
#include "../EdoyunNet/TcpConnection.h"
#include "LoadBanceServer.h"
// 继承基类，复用TCP连接基础能力
class LoadBanceConnection : public TcpConnection
{
public:
	// 构造函数：接收负载均衡服务器对象、任务调度器、socket fd
	LoadBanceConnection(std::shared_ptr<LoadBanceServer> loadbance_server,
		TaskScheduler* task_scheduler, int sockfd);
	
	~LoadBanceConnection();
protected:
// 断开连接回调（预留扩展）
    void DisConnection();
	// 读事件处理（覆盖基类逻辑）
	bool OnRead(BufferReader& buffer);
	// 请求超时校验
	bool IsTimeout(uint64_t timestamp);
	// 数据包解析与分发；返回 false 表示需要等待更多数据
	bool HandleMessage(BufferReader& buffer);
	// 登录请求处理
	void HnadleLogin(BufferReader& buffer);
	// 监控信息上报处理
	void HandleMinoterInfo(BufferReader& buffer);
	private:
	int socket_;
	std::weak_ptr<LoadBanceServer> loadbance_server_;
};
#endif