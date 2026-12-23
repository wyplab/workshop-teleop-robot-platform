#ifndef _RTMP_MESSAGE_H_
#define _RTMP_MESSAGE_H_
#include <cstdint>
#include <memory>

//msgheader
struct RtmpMessageHeader
{
    uint8_t timestamp[3];  // 3字节时间戳
    uint8_t lenght[3];     // 3字节消息长度
    uint8_t type_id;       // 1字节消息类型ID
    uint8_t stream_id[4];  // 4字节 流 id 小端存储
};

// 定义一个消息
struct RtmpMessage
{
    uint32_t timestamp = 0;         // 头部原始3字节字段
    uint32_t lenght = 0;            // 消息长度
    uint8_t  type_id = 0;           // 消息类型ID
    uint32_t stream_id = 0;         // 流ID
    uint32_t extend_timestamp = 0;  // 扩展时间戳

    uint64_t _timestamp = 0;        // 还原后的绝对时间戳（ms）
    uint32_t timestamp_delta = 0;   // 上一条消息的时间戳增量（fmt=1/2/3 复用）
    bool     has_ext_ts = false;    // 本 CSID 上一条 chunk 是否携带扩展时间戳
    uint8_t  codeId = 0;            // 编码类型ID

    uint32_t csid = 0;
    uint32_t index = 0;             // 当前已接收的负载数据长度
    std::shared_ptr<char> playload = nullptr;  // 消息负载数据

    // 重置消息体状态（保留 _timestamp / timestamp_delta / has_ext_ts / lenght / type_id / stream_id 供 fmt=1/2/3 复用）
    void Clear()
    {
        index = 0;
        timestamp = 0;
        extend_timestamp = 0;
        if(lenght > 0)
        {
            playload.reset(new char[lenght],std::default_delete<char[]>());
        }
    }

    // 是否解析完成
    bool IsCompleted() const
    {
        if(index == lenght && lenght > 0 && playload != nullptr)
        {
            return true;
        }
        return false;
    }
};
#endif