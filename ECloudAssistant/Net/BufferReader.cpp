#include "BufferReader.h"
#include "TcpSocket.h"
#include <algorithm>
#include <cstring>

// 类内 static const 成员若被 odr-use（例如绑定到 const& 形参），
// C++ 要求提供类外定义，否则链接期报 undefined reference。
const uint32_t BufferReader::MAX_BYTES_PER_READ;
const uint32_t BufferReader::MAX_BUFFER_SIZE;

BufferReader::BufferReader(uint32_t initial_size)
{
    buffer_.resize(initial_size);
}

BufferReader::~BufferReader()
{
}

void BufferReader::Retrieve(size_t len)
{
    if (len >= ReadableBytes())
    {
        RetrieveAll();
        return;
    }

    reader_index_ += len;

    // 读指针走过一半就搬移一次，否则 vector 只会无限增长
    if (reader_index_ >= buffer_.size() / 2)
    {
        size_t readable = ReadableBytes();
        ::memmove(buffer_.data(), buffer_.data() + reader_index_, readable);
        reader_index_ = 0;
        writer_index_ = readable;
    }
}

void BufferReader::MakeSpace()
{
    if (WritableBytes() >= MAX_BYTES_PER_READ)
    {
        return;
    }

    // 优先回收已读空间
    if (reader_index_ > 0)
    {
        size_t readable = ReadableBytes();
        ::memmove(buffer_.data(), buffer_.data() + reader_index_, readable);
        reader_index_ = 0;
        writer_index_ = readable;
    }

    if (WritableBytes() >= MAX_BYTES_PER_READ)
    {
        return;
    }

    if (buffer_.size() + MAX_BYTES_PER_READ <= MAX_BUFFER_SIZE)
    {
        buffer_.resize(buffer_.size() + MAX_BYTES_PER_READ);
        return;
    }

    // 已到上限：只能靠上面的搬移回收空间
}

int BufferReader::Read(int fd)
{
    MakeSpace();

    uint32_t space = std::min<uint32_t>(MAX_BYTES_PER_READ, WritableBytes());
    if (space == 0)
    {
        // 缓冲区满且无法搬移，说明对端在灌数据而协议没把包拆走
        return -2;
    }

    int bytes_read = ::recv(fd, BeginWrite(), static_cast<int>(space), 0);
    if (bytes_read > 0)
    {
        writer_index_ += static_cast<size_t>(bytes_read);
        return bytes_read;
    }
    if (bytes_read == 0)
    {
        return 0;   // 对端关闭
    }

    int error = WSAGetLastError();
    if (error == WSAEWOULDBLOCK || error == WSAEINTR)
    {
        return -1;  // 暂无数据
    }
    return -2;
}

uint32_t BufferReader::ReadAll(std::string& data)
{
    uint32_t size = ReadableBytes();
    if (size > 0)
    {
        data.assign(Peek(), size);
        RetrieveAll();
    }
    return size;
}

uint32_t ReadUint32BE(char* data)
{
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
            static_cast<uint32_t>(p[3]);
}

uint32_t ReadUint32LE(char* data)
{
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    return (static_cast<uint32_t>(p[3]) << 24) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[1]) << 8)  |
            static_cast<uint32_t>(p[0]);
}

uint32_t ReadUint24BE(char* data)
{
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    return (static_cast<uint32_t>(p[0]) << 16) |
           (static_cast<uint32_t>(p[1]) << 8)  |
            static_cast<uint32_t>(p[2]);
}

uint32_t ReadUint24LE(char* data)
{
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    return (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[1]) << 8)  |
            static_cast<uint32_t>(p[0]);
}

uint16_t ReadUint16BE(char* data)
{
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint16_t ReadUint16LE(char* data)
{
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    return static_cast<uint16_t>((static_cast<uint16_t>(p[1]) << 8) | p[0]);
}
