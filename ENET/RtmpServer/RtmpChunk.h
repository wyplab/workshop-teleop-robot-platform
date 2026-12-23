//
// 职责边界（与 ECloudAssistant/Pusher/rtmp/ 同源实现）：本目录是服务端
// （RtmpSvr 的会话分发）所用 RTMP 协议栈；发布端在客户端 Pusher/rtmp 独立实现。
// amf / RtmpChunk / RtmpHandshake 两端语义一致（已逐行核对，差异仅为各自的
// Net 缓冲层 include 路径）；本目录注释更完整，加固逻辑双向回移。
// 见根 README「RTMP 双端实现说明」。
//
#include "../EdoyunNet/BufferReader.h"
#include "../EdoyunNet/BufferWriter.h"
#include "RtmpMessage.h"
#include <map>

class RtmpChunk
{
public:
    // 解析状态，是解析的头还是解析的body
    // 枚举类型
    enum State
    {
        PARSE_HEADER,  // 正在解析 Chunk 头部
        PARSE_BODY,    // 正在解析 Chunk 身体
    };
    RtmpChunk();
    virtual ~RtmpChunk();
    // 解析输入数据，输出完整RTMP消息
    int Parse(BufferReader& in_buffer,RtmpMessage& out_rtmp_msg);
    // 将RTMP消息拆分为块
    int CreateChunk(uint32_t csid,RtmpMessage& in_msg,char* buf,uint32_t buf_size);
    
    // 设置输入/输出块大小（默认128字节）
    void SetInChunkSize(uint32_t in_chunk_size)
    {
        in_chunk_size_ = in_chunk_size;
    }
    void SetOutChunkSize(uint32_t out_chunk_size)
    {
        out_chunk_size_ = out_chunk_size;
    }
    void Clear()
    {
        rtmp_message_.clear();
    }
    int GetStreamId()const{
        return stream_id_;
    }
protected:
    int ParseChunkHeader(BufferReader& buffer);  // 解析 Chunk 头部（包括基础头部和消息头部）。
    int ParseChunkBody(BufferReader& buffer);    // 解析 Chunk 身体数据，将其缓存到对应的 RtmpMessage 中，直到消息完整（所有分块都被接收）。
    int CreateBasicHeader(uint8_t fmt,uint32_t csid,char* buf);   // 创建基本头部
    int CreateMessageHeader(uint8_t fmt,RtmpMessage& rtmp_msg,char* buf);  // 创建消息头部
private:
    State state_;    // 当前解析状态（头部/体部）
    int chunk_stream_id_ = 0;  // 当前处理的块流ID（CSID）
    static int stream_id_;     // 静态流ID（用于标识Chunk实例）
    uint32_t in_chunk_size_ = 128;  // 接收块的最大大小（来自对端）
    uint32_t out_chunk_size_ = 128;  // 发送块的最大大小（本端）

    // 缓存不同CSID对应的消息（用于组装完整消息）
    std::map<int,RtmpMessage> rtmp_message_;
    // 不同fmt对应的消息头部长度（fmt 0-3）
    const int KChunkMessageHeaderLenght[4] = {11,7,3,0};
};