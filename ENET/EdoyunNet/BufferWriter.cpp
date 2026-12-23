#include "BufferWriter.h"
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <errno.h>
#include <stdio.h>

BufferWriter::BufferWriter(int capacity, uint64_t bytes)
    : limit_(bytes), max_queue_length_(capacity)
{
}

bool BufferWriter::Append(std::shared_ptr<char> data, uint32_t size, uint32_t index)
{
    if(!data || size <= index || size-index > limit_-pending_)
    {
        return false;
    }
    if(static_cast<int>(buffer_.size()) >= max_queue_length_)
    {
        return false;
    }
    Packet pkt;
    pkt.data = std::move(data);
    pkt.size = size;
    pkt.writeIndex = index;
    buffer_.emplace(std::move(pkt));
    pending_ += size-index;
    return true;
}

bool BufferWriter::Append(const char *data, uint32_t size, uint32_t index)
{
    if(!data || size <= index || size-index > limit_-pending_)
    {
        return false;
    }
    if(static_cast<int>(buffer_.size()) >= max_queue_length_)
    {
        return false;
    }

    Packet pkt;
    pkt.data.reset(new char[size], std::default_delete<char[]>());
    memcpy(pkt.data.get(), data, size);
    pkt.size = size;
    pkt.writeIndex = index;
    buffer_.emplace(std::move(pkt));
    pending_ += size-index;
    return true;
}

int BufferWriter::Send(int sockfd)
{
    int ret = 0;
    int count = 1;

    do
    {
        if(buffer_.empty())
        {
            return 0;
        }
        count -= 1;

        Packet &pkt = buffer_.front();
        ret = static_cast<int>(::send(sockfd,
                                      pkt.data.get() + pkt.writeIndex,
                                      pkt.size - pkt.writeIndex,
                                      MSG_NOSIGNAL));
        if(ret > 0)
        {
            pending_ -= static_cast<uint32_t>(ret);
            pkt.writeIndex += static_cast<uint32_t>(ret);
            if(pkt.size == pkt.writeIndex)
            {
                count += 1;
                buffer_.pop();
            }
        }
        else if(ret < 0)
        {
            if(errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
            {
                // 暂时发不出去，不是错误，交给 EPOLLOUT 继续
                ret = 0;
            }
            else
            {
                // 真正的错误（EPIPE / ECONNRESET 等），保留负值给上层关闭连接
                return ret;
            }
        }
        else
        {
            // ret == 0：对端已不可写
            return -1;
        }
    } while(count > 0);

    return ret;
}

void WriteUint32BE(char *p, uint32_t value)
{
    p[0] = static_cast<char>(value >> 24);
    p[1] = static_cast<char>(value >> 16);
    p[2] = static_cast<char>(value >> 8);
    p[3] = static_cast<char>(value & 0xff);
}

void WriteUint32LE(char *p, uint32_t value)
{
    p[0] = static_cast<char>(value & 0xff);
    p[1] = static_cast<char>(value >> 8);
    p[2] = static_cast<char>(value >> 16);
    p[3] = static_cast<char>(value >> 24);
}

void WriteUint24BE(char *p, uint32_t value)
{
    p[0] = static_cast<char>(value >> 16);
    p[1] = static_cast<char>(value >> 8);
    p[2] = static_cast<char>(value & 0xff);
}

void WriteUint24LE(char *p, uint32_t value)
{
    // 小端：低字节在前
    p[0] = static_cast<char>(value & 0xff);
    p[1] = static_cast<char>(value >> 8);
    p[2] = static_cast<char>(value >> 16);
}

void WriteUint16BE(char *p, uint32_t value)
{
    p[0] = static_cast<char>(value >> 8);
    p[1] = static_cast<char>(value & 0xff);
}

void WriteUint16LE(char *p, uint32_t value)
{
    p[0] = static_cast<char>(value & 0xff);
    p[1] = static_cast<char>(value >> 8);
}
