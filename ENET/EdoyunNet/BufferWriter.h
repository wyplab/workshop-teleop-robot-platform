#ifndef _BUFFERWRITER_H_
#define _BUFFERWRITER_H_
#include <memory>
#include <queue>
#include <cstdint>
#include <chrono>

// 字节序写入工具函数声明（网络字节序/主机字节序转换）
void WriteUint32BE(char* p,uint32_t value); // 32位无符号整数 大端写入
void WriteUint32LE(char* p,uint32_t value); // 32位无符号整数 小端写入
void WriteUint24BE(char* p,uint32_t value); // 24位无符号整数 大端写入
void WriteUint24LE(char* p,uint32_t value); // 24位无符号整数 小端写入
void WriteUint16BE(char* p,uint32_t value); // 16位无符号整数 大端写入
void WriteUint16LE(char* p,uint32_t value); // 16位无符号整数 小端写入

class BufferWriter
{
public:
	//    // 构造：指定队列容量，默认10000
	BufferWriter(int capacity = kMaxQueueLength, uint64_t bytes = UINT64_MAX);
	~BufferWriter() {}

	bool Append(std::shared_ptr<char> data, uint32_t size, uint32_t index=0);
	bool Append(const char* data, uint32_t size, uint32_t index=0);
	int Send(int sockfd);

	bool IsEmpty() const 
	{ return buffer_.empty(); }

	bool IsFull() const 
	{ return ((int)buffer_.size() >= max_queue_length_ ? true : false); }

	uint32_t Size() const 
	{ return (uint32_t)buffer_.size(); }
	
    uint64_t PendingBytes() const { return pending_; }
    int64_t AgeMs() const {
        return buffer_.empty()?0:std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-buffer_.front().queued).count();
    }
private:
    uint64_t pending_ = 0;
    uint64_t limit_;
	struct Packet
	{
		std::shared_ptr<char> data;
		uint32_t size;
		uint32_t writeIndex;
        std::chrono::steady_clock::time_point queued = std::chrono::steady_clock::now();
	};

	std::queue<Packet> buffer_;		
	int max_queue_length_ = 0;
	static const int kMaxQueueLength = 10000;
};
#endif