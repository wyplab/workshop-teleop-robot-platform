#include "BufferWriter.h"
#include <string.h>
#include "TcpSocket.h"

BufferWriter::BufferWriter(int capacity)
    :max_queue_length_(capacity)
{
}

bool BufferWriter::Append(std::shared_ptr<char> data, uint32_t size, uint32_t index)
{
    if (size <= index)
    {
        return false;
    }
    if (static_cast<int>(buffer_.size()) >= max_queue_length_)
    {
        return false;
    }
    Packet pkt = {data, size, index};
    buffer_.emplace(std::move(pkt));
    return true;
}

bool BufferWriter::Append(const char* data, uint32_t size, uint32_t index)
{
    if (size <= index)
    {
        return false;
    }
    if (static_cast<int>(buffer_.size()) >= max_queue_length_)
    {
        return false;
    }

    Packet pkt;
    pkt.data.reset(new char[size], std::default_delete<char[]>());
    memcpy(pkt.data.get(), data, size);
    pkt.size = size;
    pkt.writeIndex = index;
    buffer_.emplace(std::move(pkt));
    return true;
}

int BufferWriter::Send(int sockfd)
{
    int ret = 0;
    int count = 1;
    do {
        if (buffer_.empty())
        {
            return 0;
        }
        count -= 1;

        Packet& pkt = buffer_.front();
        ret = ::send(sockfd, pkt.data.get() + pkt.writeIndex,
                     static_cast<int>(pkt.size - pkt.writeIndex), 0);

        if (ret > 0)
        {
            pkt.writeIndex += ret;
            if (pkt.size == pkt.writeIndex)
            {
                count += 1;
                buffer_.pop();
            }
        }
        else if (ret == 0)
        {
            // 对端已关闭
            ret = -1;
            break;
        }
        else
        {
            int error = WSAGetLastError();
            if (error == WSAEWOULDBLOCK || error == WSAEINPROGRESS || error == WSAEINTR)
            {
                ret = 0;   // 发送缓冲满，下次再发
            }
            else
            {
                ret = -1;  // 真正的错误，交给上层断开
            }
            break;
        }
    } while (count > 0);

    return ret;
}

void WriteUint32BE(char* p, uint32_t value)
{
    p[0] = static_cast<char>(value >> 24);
    p[1] = static_cast<char>(value >> 16);
    p[2] = static_cast<char>(value >> 8);
    p[3] = static_cast<char>(value & 0xff);
}

void WriteUint32LE(char* p, uint32_t value)
{
    p[0] = static_cast<char>(value & 0xff);
    p[1] = static_cast<char>(value >> 8);
    p[2] = static_cast<char>(value >> 16);
    p[3] = static_cast<char>(value >> 24);
}

void WriteUint24BE(char* p, uint32_t value)
{
    p[0] = static_cast<char>(value >> 16);
    p[1] = static_cast<char>(value >> 8);
    p[2] = static_cast<char>(value & 0xff);
}

void WriteUint24LE(char* p, uint32_t value)
{
    // 原实现把 >>16 写在 p[1]、>>8 写在 p[2]，字节序是反的
    p[0] = static_cast<char>(value & 0xff);
    p[1] = static_cast<char>(value >> 8);
    p[2] = static_cast<char>(value >> 16);
}

void WriteUint16BE(char* p, uint32_t value)
{
    p[0] = static_cast<char>(value >> 8);
    p[1] = static_cast<char>(value & 0xff);
}

void WriteUint16LE(char* p, uint32_t value)
{
    p[0] = static_cast<char>(value & 0xff);
    p[1] = static_cast<char>(value >> 8);
}
