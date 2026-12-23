#include "RtmpChunk.h"
#include <string.h>

int RtmpChunk::stream_id_ = 0;  // 初始化静态成员变量，用于标识 Chunk 实例的唯一ID

RtmpChunk::RtmpChunk()
{
    state_ = PARSE_HEADER;  // 初始状态设为“解析头部”
    chunk_stream_id_ = -1;  // 初始化块流ID为-1（无效值）
    ++stream_id_ ;   // 静态ID自增，确保每个实例唯一
}

RtmpChunk::~RtmpChunk()
{
}

// 入口方法
int RtmpChunk::Parse(BufferReader &in_buffer, RtmpMessage &out_rtmp_msg)
{
    int ret = 0;
    if(!in_buffer.ReadableBytes()) // 检查输入缓冲区是否有可读数据
    {
        return 0;
    }

    if(state_ == PARSE_HEADER)   // 当前状态为“解析头部”
    {
        ret = ParseChunkHeader(in_buffer);   // 调用头部解析函数
    }
    else  // 当前状态为“解析体部”
    {
        ret = ParseChunkBody(in_buffer);    // 调用体部 解析函数
        if(ret > 0 && chunk_stream_id_ >= 0)  // 体部解析成功且块流ID有效
        {
            auto& rtmp_msg = rtmp_message_[chunk_stream_id_];    // 获取当前CSID对应的消息
            if(rtmp_msg.index == rtmp_msg.lenght)  // 消息已完整（已读取长度=总长度）
            {
                // _timestamp 已在 ParseChunkHeader 中按 fmt=0/1/2/3 精确还原，这里不再重复累加
                out_rtmp_msg = rtmp_msg;  // 输出完整消息
                chunk_stream_id_ = -1;    // 重置块流ID（无效化）
                rtmp_msg.Clear();         // 清空缓存的消息体（保留时间基供后续 fmt=1/2/3 复用）
            }
        }
    }
    return ret;  // 返回本次解析的字节数（>0成功，0等待，-1失败）
}

// 创建块流程
int RtmpChunk::CreateChunk(uint32_t csid, RtmpMessage &in_msg, char *buf, uint32_t buf_size)
{
    uint32_t buf_offset = 0, playload_offset = 0;  // 缓冲区写入偏移量,消息体读取偏移量
    uint32_t remaining = in_msg.lenght;
    uint32_t chunks = (remaining > 0) ? ((remaining - 1) / out_chunk_size_ + 1) : 1;
    // 估算所需缓冲区大小（消息体长度 + 每块 basic header + 扩展时间戳 + 首块 message header）
    uint32_t capacity = remaining + chunks * 8 + 16;
    if(buf_size < capacity)  // 如果提供的缓冲区不足，返回错误
    {
        return -1;
    }
    // 生成第一个块的基本头部（fmt=0，完整头部）
    buf_offset += CreateBasicHeader(0,csid,buf + buf_offset);
    // 生成第一个块的消息头部（fmt=0，包含完整信息）
    buf_offset += CreateMessageHeader(0,in_msg,buf + buf_offset);
    // 若时间戳≥0xFFFFFF，添加4字节扩展时间戳（写绝对时间戳的低32位，而非未赋值的 extend_timestamp）
    if(in_msg._timestamp >= 0xffffff)
    {
        WriteUint32BE((char*)buf + buf_offset,static_cast<uint32_t>(in_msg._timestamp));
        buf_offset += 4;
    }
    // 拆分消息体为多个块（按out_chunk_size_分割）
    while (remaining > 0)
    {
        if(remaining > out_chunk_size_)  // 剩余数组超过块大小,需拆分
        {
            // 复制当前块的数据(不超过块大小)
            memcpy(buf + buf_offset,in_msg.playload.get() + playload_offset,out_chunk_size_);
            playload_offset += out_chunk_size_;
            buf_offset += out_chunk_size_;
            remaining -= out_chunk_size_;

            buf_offset += CreateBasicHeader(3,csid,buf + buf_offset);
            if(in_msg._timestamp >= 0xffffff)
            {
                WriteUint32BE(buf + buf_offset,static_cast<uint32_t>(in_msg._timestamp));
                buf_offset += 4;
            }
        }
        else //最后一个包
        {
            memcpy(buf + buf_offset,in_msg.playload.get() + playload_offset,remaining);
            buf_offset += remaining;  // 移动缓冲区偏移
            remaining = 0;            // 剩余长度清零
            break;   // 退出循环
        }
    }

    return buf_offset;  // 返回总写入字节数
}

// 解析chunk头部
int RtmpChunk::ParseChunkHeader(BufferReader &buffer)
{
    /*
    快头部由基本头部(Basic Header)和消息头部(Message Header)组成, 用于描述块的元信息.
    
    基本头部解析:
    fmt（2 位）：块格式，决定消息头部的复用程度（0-3，值越小信息越完整）。
    csid（块流 ID，6 位基础位 + 扩展位）：标识块所属的流，用于区分不同消息流。
    
    */
    uint32_t bytes_used = 0;   // 已经解析的字节数
    uint8_t* buf = (uint8_t*)buffer.Peek();  // 获取缓冲区数据指针
    uint32_t buf_size = buffer.ReadableBytes();  // 缓冲区可读字节数
    
    // 解析基本头部
    uint8_t flags = buf[bytes_used];    // 基本头部第1字节（包含fmt和csid低6位）
    uint8_t fmt = (flags >> 6);  // 取高2位作为fmt (0-3,标识头部复用类型)
    if(fmt >= 4)    //fmt 0-3, 无效则返回错误
    {
        return -1;
    }
    bytes_used += 1;  // 跳过flags字节
    uint32_t csid = flags & 0x3f;  // 取低6位作为csid基础值

    // 扩展CSID（根据基础值判断长度）
    if(csid == 0)   //2字节 ：csid = 64 + 后续1字节
    {
        if(buf_size < (bytes_used + 1))  // 缓冲区不足（需额外1字节）
        {
            return 0;  // 等待更多数据
        }

        csid = static_cast<uint32_t>(buf[bytes_used]) + 64;  // 计算实际CSID
        bytes_used += 1;    // 跳过第2字节
    }
    else if(csid == 1) // 3字节：实际值 = 64 + 第2字节 + 第3字节*256
    {
        if(buf_size < (bytes_used + 2))
        {
            return 0;
        }
        csid = static_cast<uint32_t>(buf[bytes_used + 1]) * 256 + buf[bytes_used] + 64;
        bytes_used += 2;
    }
    // else：csid<64，占1字节，无需额外处理
    // 解析消息头部（Message Header）
    uint32_t header_len = KChunkMessageHeaderLenght[fmt];  // fmt=0→11字节，fmt=1→7字节等
    if(buf_size < (header_len + bytes_used))    // 缓冲区不足（消息头部不完整）
    {
        return 0;
    }

    RtmpMessageHeader header;   // 消息头部结构体
    memset(&header,0,sizeof(RtmpMessageHeader));   // 初始化
    memcpy(&header,buf + bytes_used,header_len);   // 读取消息头部数据
    bytes_used += header_len;    // 跳过消息头部字节

    // 关联到当前CSID的消息（首次解析时自动创建）
    auto& rtmp_msg = rtmp_message_[csid];

    // 先检查扩展时间戳字节是否齐全，避免半包时提前污染 rtmp_msg 状态
    uint32_t raw_ts = (fmt <= 2) ? ReadUint24BE((char*)header.timestamp) : 0;
    bool need_ext_ts = (fmt <= 2) ? (raw_ts >= 0xffffff) : rtmp_msg.has_ext_ts;
    uint32_t extend_timestamp = 0;
    if(need_ext_ts)
    {
        if(buf_size < (bytes_used + 4))  // 缓冲区不足（需4字节扩展时间戳）
        {
            return 0;
        }
        extend_timestamp = ReadUint32BE((char*)buf + bytes_used);  // 读取扩展时间戳
        bytes_used += 4;  // 跳扩展时间戳字节
    }

    chunk_stream_id_ = rtmp_msg.csid = csid;  // 更新当前块流ID
    // fmt=0或1：需要更新消息长度和类型ID
    if(fmt == 0 || fmt == 1)
    {
        uint32_t lenght = ReadUint24BE((char*)header.lenght);   // 3字节大端转长度
        // 若长度变化或未分配负载内存，重新初始化
        if(rtmp_msg.lenght != lenght || !rtmp_msg.playload)
        {
            rtmp_msg.lenght = lenght;  // 设置消息总长度
            if(rtmp_msg.lenght > 0)
            {
                rtmp_msg.playload.reset(new char[rtmp_msg.lenght],std::default_delete<char[]>());
            }
            else
            {
                rtmp_msg.playload.reset();
            }
        }
        rtmp_msg.index = 0;  // 重置已读取索引（新消息开始）
        rtmp_msg.type_id = header.type_id;  // 消息类型ID（如视频/音频）
    }

    // fmt=0：需要解析流ID（4字节小端）
    if(fmt == 0)
    {
        rtmp_msg.stream_id = ReadUint32LE((char*)header.stream_id);
    }

    // 按 RTMP 1.0 规范更新时间戳：仅在新消息首块（index == 0）更新，续块（index > 0）不动时间戳
    if(rtmp_msg.index == 0)
    {
        rtmp_msg.has_ext_ts = need_ext_ts;
        if(fmt == 0)  // fmt=0：绝对时间戳
        {
            uint64_t abs_ts = need_ext_ts ? static_cast<uint64_t>(extend_timestamp)
                                          : static_cast<uint64_t>(raw_ts);
            rtmp_msg._timestamp = abs_ts;
            rtmp_msg.timestamp = raw_ts;
            rtmp_msg.extend_timestamp = extend_timestamp;
            rtmp_msg.timestamp_delta = 0;
        }
        else if(fmt == 1 || fmt == 2)  // fmt=1/2：相对增量
        {
            uint32_t delta = need_ext_ts ? extend_timestamp : raw_ts;
            rtmp_msg.timestamp_delta = delta;
            rtmp_msg._timestamp += delta;
            rtmp_msg.timestamp = raw_ts;
            rtmp_msg.extend_timestamp = extend_timestamp;
        }
        else  // fmt=3 且 index==0：复用上一条消息的 timestamp_delta
        {
            if(need_ext_ts)
            {
                rtmp_msg.timestamp_delta = extend_timestamp;
            }
            rtmp_msg._timestamp += rtmp_msg.timestamp_delta;
        }
    }

    state_ = (rtmp_msg.lenght > 0) ? PARSE_BODY : PARSE_HEADER;
    buffer.Retrieve(bytes_used);  // 移动缓冲区读指针（已解析数据不再处理）
    return bytes_used;  // 返回本次解析的字节数
}

// 体部解析方法 ParseChunkBody
int RtmpChunk::ParseChunkBody(BufferReader &buffer)
{
    uint32_t bytes_used = 0;  // 已解析的字节数
    uint8_t* buf = (uint8_t*)buffer.Peek();  // 缓冲区数据指针
    uint32_t buf_size = buffer.ReadableBytes();  // 可读字节数

    if(chunk_stream_id_ < 0)  // 块流ID无效（头部解析失败）
    {
        return -1;  // 返回错误
    }

    auto& rtmp_msg = rtmp_message_[chunk_stream_id_];  // 获取当前CSID的消息
    // 计算当前块可读取的体部大小（不超过剩余消息长度和块大小）
    uint32_t chunk_size = rtmp_msg.lenght - rtmp_msg.index;
    if(chunk_size > in_chunk_size_)
    {
        chunk_size = in_chunk_size_;  // 受块大小限制
    }

    if(buf_size < (chunk_size + bytes_used))  // 缓冲区不足（体部不完整）
    {
        return 0;  // 等待更多数据
    }
    // 检查是否超出消息总长度（防溢出）
    if(rtmp_msg.index + chunk_size > rtmp_msg.lenght)
    {
        return -1;  // 数据异常，返回错误
    }
    // 复制体部数据到消息负载
    memcpy(rtmp_msg.playload.get() + rtmp_msg.index,buf + bytes_used,chunk_size);
    bytes_used += chunk_size;  // 累加已解析字节数
    rtmp_msg.index += chunk_size;  // 更新已读取索引
    // 若消息完整（已读长度=总长度）或当前块已满（达到块大小），切换回头部解析状态
    if(rtmp_msg.index >= rtmp_msg.lenght || rtmp_msg.index % in_chunk_size_ == 0)
    { //解析出一个完整的message
        state_ = PARSE_HEADER;
    }
    buffer.Retrieve(bytes_used);  // 移动缓冲区读指针
    return bytes_used;   // 返回本次解析的字节数
}

// 基本头部生成 CreateBasicHeader
int RtmpChunk::CreateBasicHeader(uint8_t fmt, uint32_t csid, char *buf)
{  
    int len= 0;  // 头部长度

    if(csid >= 64 + 255) //说明这个basic头占3字节
    {
        buf[len++] = (fmt << 6) | 1;  // 第1字节：高2位=fmt，低6位=1（标识3字节）
        buf[len++] = (csid - 64) & 0xff;  // 第2字节：CSID-64的低8位
        buf[len++] = ((csid - 64) >> 8) & 0xff;  // 第3字节：CSID-64的高8位
    }
    else if(csid >= 64)  // 64 ≤ CSID ≤ 64+255 → 2字节头部
    {
        buf[len++] = (fmt << 6) | 0;    // 第1字节：高2位=fmt，低6位=0（标识2字节）
        buf[len++] = (csid - 64) & 0xff;  // 第2字节：CSID-64
    }
    else  // CSID < 64 → 1字节头部
    {
        buf[len++] = (fmt << 6) | csid;  // 第1字节：高2位=fmt，低6位=CSID
    }
    return len;  // 返回头部长度
}
// 消息头部生成 CreateMessageHeader
int RtmpChunk::CreateMessageHeader(uint8_t fmt, RtmpMessage &rtmp_msg, char *buf)
{
    int len = 0;  // 头部长度

    if(fmt <= 2)  // fmt=0/1/2：包含3字节时间戳
    {
        if(rtmp_msg._timestamp < 0xffffff)
        {
            WriteUint24BE((char*)buf,(uint32_t)rtmp_msg._timestamp);  // 直接写入时间戳
        }
        else{
            WriteUint24BE((char*)buf,0xffffff);  // 直接写入时间戳
        }
        len += 3;   // 时间戳占3字节
    }
    if(fmt <= 1) // fmt=0/1：包含3字节长度+1字节类型ID
    {
        WriteUint24BE((char*)buf + len,rtmp_msg.lenght);  // 写入消息长度
        len += 3;
        buf[len++] = rtmp_msg.type_id;  // 写入消息类型ID
    }
    if(fmt == 0)  // fmt=0：包含4字节流ID（小端）
    {
        WriteUint32LE((char*)buf + len,rtmp_msg.stream_id);  // 写入流ID
        len += 4;
    }
    return len;  // 返回头部长度
}
