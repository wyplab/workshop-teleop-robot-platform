#ifndef _BUFFERREADER_H_
#define _BUFFERREADER_H_
#include <vector>
#include <cstdint>
#include <string>

uint32_t ReadUint32BE(char* data);
uint32_t ReadUint32LE(char* data);
uint32_t ReadUint24BE(char* data);
uint32_t ReadUint24LE(char* data);
uint16_t ReadUint16BE(char* data);
uint16_t ReadUint16LE(char* data);

class BufferReader
{
public:
    BufferReader(uint32_t initial_size = 2048);
    virtual ~BufferReader();

    inline uint32_t ReadableBytes() const
    {
        return static_cast<uint32_t>(writer_index_ - reader_index_);
    }

    inline uint32_t WritableBytes() const
    {
        return static_cast<uint32_t>(buffer_.size() - writer_index_);
    }

    char* Peek() { return Begin() + reader_index_; }
    const char* Peek() const { return Begin() + reader_index_; }

    void RetrieveAll()
    {
        reader_index_ = 0;
        writer_index_ = 0;
    }

    // 消费已读的 len 个字节；读指针走过一半时搬移一次，避免 vector 只增不减
    void Retrieve(size_t len);

    // 从 socket 读数据
    // 返回值： >0 读到的字节数
    //          0 对端已关闭(EOF)
    //         -1 暂无数据(WSAEWOULDBLOCK/WSAEINTR)，不是错误
    //         -2 真正的错误，或缓冲区已到上限
    int Read(int fd);

    uint32_t ReadAll(std::string& data);

    uint32_t Size() const { return static_cast<uint32_t>(buffer_.size()); }

private:
    char* Begin() { return buffer_.data(); }
    const char* Begin() const { return buffer_.data(); }
    char* BeginWrite() { return buffer_.data() + writer_index_; }
    const char* BeginWrite() const { return buffer_.data() + writer_index_; }

    // 保证至少有 MAX_BYTES_PER_READ 的可写空间（可达上限时退化为搬移）
    void MakeSpace();

private:
    std::vector<char> buffer_;
    size_t reader_index_ = 0;
    size_t writer_index_ = 0;
    static const uint32_t MAX_BYTES_PER_READ = 4096;
    static const uint32_t MAX_BUFFER_SIZE = 1024 * 1024 * 16;   // 16MB 上限
};
#endif
